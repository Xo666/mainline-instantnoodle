// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2021, Linaro Ltd <loic.poulain@linaro.org> */
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mhi.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/wwan.h>

/* MHI wwan flags */
enum mhi_wwan_flags {
	MHI_WWAN_DL_CAP,
	MHI_WWAN_UL_CAP,
	MHI_WWAN_RX_REFILL,
	MHI_WWAN_SEND_DTR,
};

#define MHI_WWAN_MAX_MTU	0x8000
#define MHI_IP_CTRL_MAGIC	0x4c525443	/* "CTRL" */
#define MHI_IP_CTRL_CMD_SER	0x11

struct mhi_ip_ctrl_msg {
	__le32 magic;
	__le32 cmd;
	u8 chid;
	u8 reserved[3];
	__le32 len;
	__le32 val;
} __packed;

struct mhi_wwan_dev {
	/* Lower level is a mhi dev, upper level is a wwan port */
	struct mhi_device *mhi_dev;
	struct wwan_port *wwan_port;

	/* State and capabilities */
	unsigned long flags;
	size_t mtu;

	/* Protect against concurrent TX and TX-completion (bh) */
	spinlock_t tx_lock;

	/* Protect RX budget and rx_refill scheduling */
	spinlock_t rx_lock;
	struct work_struct rx_refill;

	/* Node in mhi_ip_ctrl_list when bound to the IP_CTRL channel */
	struct list_head ctrl_node;

	/* RX budget is initially set to the size of the MHI RX queue and is
	 * used to limit the number of allocated and queued packets. It is
	 * decremented on data queueing and incremented on data release.
	 */
	unsigned int rx_budget;
};

static DEFINE_MUTEX(mhi_ip_ctrl_lock);
static LIST_HEAD(mhi_ip_ctrl_list);

/*
 * SDX55M apps.mbn's mhi_sio_ctrl requires DTR over the IP_CTRL MHI channel
 * (18/19) before QMI channels forward requests. Look up the sibling IP_CTRL
 * device on the same controller and transmit a 20-byte serial-state message.
 */
static void mhi_ip_ctrl_send_dtr(struct mhi_device *target_dev, bool dtr)
{
	struct mhi_wwan_dev *ctrl = NULL, *iter;
	struct mhi_ip_ctrl_msg *msg;
	struct sk_buff *skb;
	int ret;

	if (!target_dev->ul_chan)
		return;

	mutex_lock(&mhi_ip_ctrl_lock);
	list_for_each_entry(iter, &mhi_ip_ctrl_list, ctrl_node) {
		if (iter->mhi_dev->mhi_cntrl == target_dev->mhi_cntrl) {
			ctrl = iter;
			break;
		}
	}
	if (!ctrl) {
		mutex_unlock(&mhi_ip_ctrl_lock);
		return;
	}

	skb = alloc_skb(sizeof(*msg), GFP_KERNEL);
	if (!skb) {
		mutex_unlock(&mhi_ip_ctrl_lock);
		return;
	}

	msg = skb_put_zero(skb, sizeof(*msg));
	msg->magic = cpu_to_le32(MHI_IP_CTRL_MAGIC);
	msg->cmd = cpu_to_le32(MHI_IP_CTRL_CMD_SER);
	msg->chid = target_dev->ul_chan_id;
	msg->len = cpu_to_le32(sizeof(msg->val));
	msg->val = cpu_to_le32(dtr ? 1 : 0);

	spin_lock_bh(&ctrl->tx_lock);
	ret = mhi_queue_skb(ctrl->mhi_dev, DMA_TO_DEVICE, skb, sizeof(*msg),
			    MHI_EOT);
	spin_unlock_bh(&ctrl->tx_lock);
	mutex_unlock(&mhi_ip_ctrl_lock);

	if (ret) {
		dev_warn(&ctrl->mhi_dev->dev,
			 "IP_CTRL DTR %d for ch %u failed: %d\n",
			 dtr, target_dev->ul_chan_id, ret);
		kfree_skb(skb);
	} else {
		dev_dbg(&ctrl->mhi_dev->dev,
			"IP_CTRL DTR %d sent for ch %u\n",
			dtr, target_dev->ul_chan_id);
	}
}

/* Increment RX budget and schedule RX refill if necessary */
static void mhi_wwan_rx_budget_inc(struct mhi_wwan_dev *mhiwwan)
{
	spin_lock_bh(&mhiwwan->rx_lock);

	mhiwwan->rx_budget++;

	if (test_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags))
		schedule_work(&mhiwwan->rx_refill);

	spin_unlock_bh(&mhiwwan->rx_lock);
}

/* Decrement RX budget if non-zero and return true on success */
static bool mhi_wwan_rx_budget_dec(struct mhi_wwan_dev *mhiwwan)
{
	bool ret = false;

	spin_lock_bh(&mhiwwan->rx_lock);

	if (mhiwwan->rx_budget) {
		mhiwwan->rx_budget--;
		if (test_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags))
			ret = true;
	}

	spin_unlock_bh(&mhiwwan->rx_lock);

	return ret;
}

static void __mhi_skb_destructor(struct sk_buff *skb)
{
	/* RX buffer has been consumed, increase the allowed budget */
	mhi_wwan_rx_budget_inc(skb_shinfo(skb)->destructor_arg);
}

static void mhi_wwan_ctrl_refill_work(struct work_struct *work)
{
	struct mhi_wwan_dev *mhiwwan = container_of(work, struct mhi_wwan_dev, rx_refill);
	struct mhi_device *mhi_dev = mhiwwan->mhi_dev;

	while (mhi_wwan_rx_budget_dec(mhiwwan)) {
		struct sk_buff *skb;

		skb = alloc_skb(mhiwwan->mtu, GFP_KERNEL);
		if (!skb) {
			mhi_wwan_rx_budget_inc(mhiwwan);
			break;
		}

		/* To prevent unlimited buffer allocation if nothing consumes
		 * the RX buffers (passed to WWAN core), track their lifespan
		 * to not allocate more than allowed budget.
		 */
		skb->destructor = __mhi_skb_destructor;
		skb_shinfo(skb)->destructor_arg = mhiwwan;

		if (mhi_queue_skb(mhi_dev, DMA_FROM_DEVICE, skb, mhiwwan->mtu, MHI_EOT)) {
			dev_err(&mhi_dev->dev, "Failed to queue buffer\n");
			kfree_skb(skb);
			break;
		}
	}
}

static int mhi_wwan_ctrl_start(struct wwan_port *port)
{
	struct mhi_wwan_dev *mhiwwan = wwan_port_get_drvdata(port);
	int ret;

	/* Start mhi device's channel(s) */
	ret = mhi_prepare_for_transfer(mhiwwan->mhi_dev);
	if (ret)
		return ret;

	/* Don't allocate more buffers than MHI channel queue size */
	mhiwwan->rx_budget = mhi_get_free_desc_count(mhiwwan->mhi_dev, DMA_FROM_DEVICE);

	/* Add buffers to the MHI inbound queue */
	if (test_bit(MHI_WWAN_DL_CAP, &mhiwwan->flags)) {
		set_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags);
		mhi_wwan_ctrl_refill_work(&mhiwwan->rx_refill);
	}

	if (test_bit(MHI_WWAN_SEND_DTR, &mhiwwan->flags))
		mhi_ip_ctrl_send_dtr(mhiwwan->mhi_dev, true);

	return 0;
}

static void mhi_wwan_ctrl_stop(struct wwan_port *port)
{
	struct mhi_wwan_dev *mhiwwan = wwan_port_get_drvdata(port);

	if (test_bit(MHI_WWAN_SEND_DTR, &mhiwwan->flags))
		mhi_ip_ctrl_send_dtr(mhiwwan->mhi_dev, false);

	spin_lock_bh(&mhiwwan->rx_lock);
	clear_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags);
	spin_unlock_bh(&mhiwwan->rx_lock);

	cancel_work_sync(&mhiwwan->rx_refill);

	mhi_unprepare_from_transfer(mhiwwan->mhi_dev);
}

static int mhi_wwan_ctrl_tx(struct wwan_port *port, struct sk_buff *skb)
{
	struct mhi_wwan_dev *mhiwwan = wwan_port_get_drvdata(port);
	int ret;

	if (skb->len > mhiwwan->mtu)
		return -EMSGSIZE;

	if (!test_bit(MHI_WWAN_UL_CAP, &mhiwwan->flags))
		return -EOPNOTSUPP;

	/* Queue the packet for MHI transfer and check fullness of the queue */
	spin_lock_bh(&mhiwwan->tx_lock);
	ret = mhi_queue_skb(mhiwwan->mhi_dev, DMA_TO_DEVICE, skb, skb->len, MHI_EOT);
	if (mhi_queue_is_full(mhiwwan->mhi_dev, DMA_TO_DEVICE))
		wwan_port_txoff(port);
	spin_unlock_bh(&mhiwwan->tx_lock);

	return ret;
}

static const struct wwan_port_ops wwan_pops = {
	.start = mhi_wwan_ctrl_start,
	.stop = mhi_wwan_ctrl_stop,
	.tx = mhi_wwan_ctrl_tx,
};

static void mhi_ul_xfer_cb(struct mhi_device *mhi_dev,
			   struct mhi_result *mhi_result)
{
	struct mhi_wwan_dev *mhiwwan = dev_get_drvdata(&mhi_dev->dev);
	struct wwan_port *port = mhiwwan->wwan_port;
	struct sk_buff *skb = mhi_result->buf_addr;

	dev_dbg(&mhi_dev->dev, "%s: status: %d xfer_len: %zu\n", __func__,
		mhi_result->transaction_status, mhi_result->bytes_xferd);

	/* MHI core has done with the buffer, release it */
	consume_skb(skb);

	if (!port)
		return;

	/* There is likely new slot available in the MHI queue, re-allow TX */
	spin_lock_bh(&mhiwwan->tx_lock);
	if (!mhi_queue_is_full(mhiwwan->mhi_dev, DMA_TO_DEVICE))
		wwan_port_txon(port);
	spin_unlock_bh(&mhiwwan->tx_lock);
}

static void mhi_dl_xfer_cb(struct mhi_device *mhi_dev,
			   struct mhi_result *mhi_result)
{
	struct mhi_wwan_dev *mhiwwan = dev_get_drvdata(&mhi_dev->dev);
	struct wwan_port *port = mhiwwan->wwan_port;
	struct sk_buff *skb = mhi_result->buf_addr;

	dev_dbg(&mhi_dev->dev, "%s: status: %d receive_len: %zu\n", __func__,
		mhi_result->transaction_status, mhi_result->bytes_xferd);

	if (mhi_result->transaction_status &&
	    mhi_result->transaction_status != -EOVERFLOW) {
		kfree_skb(skb);
		return;
	}

	/* MHI core does not update skb->len, do it before forward */
	skb_put(skb, mhi_result->bytes_xferd);
	if (!port) {
		if (skb->len >= sizeof(struct mhi_ip_ctrl_msg)) {
			const struct mhi_ip_ctrl_msg *msg = (const void *)skb->data;

			dev_dbg(&mhi_dev->dev,
				"IP_CTRL rx cmd=0x%x ch=%u len=%u val=0x%x\n",
				le32_to_cpu(msg->cmd), msg->chid,
				le32_to_cpu(msg->len), le32_to_cpu(msg->val));
		}
		consume_skb(skb);
		return;
	}
	wwan_port_rx(port, skb);

	/* Do not increment rx budget nor refill RX buffers now, wait for the
	 * buffer to be consumed. Done from __mhi_skb_destructor().
	 */
}

static int mhi_wwan_ctrl_probe(struct mhi_device *mhi_dev,
			       const struct mhi_device_id *id)
{
	struct mhi_controller *cntrl = mhi_dev->mhi_cntrl;
	struct mhi_wwan_dev *mhiwwan;
	struct wwan_port *port;
	int ret;

	mhiwwan = kzalloc(sizeof(*mhiwwan), GFP_KERNEL);
	if (!mhiwwan)
		return -ENOMEM;

	mhiwwan->mhi_dev = mhi_dev;
	mhiwwan->mtu = MHI_WWAN_MAX_MTU;
	INIT_WORK(&mhiwwan->rx_refill, mhi_wwan_ctrl_refill_work);
	INIT_LIST_HEAD(&mhiwwan->ctrl_node);
	spin_lock_init(&mhiwwan->tx_lock);
	spin_lock_init(&mhiwwan->rx_lock);

	if (mhi_dev->dl_chan)
		set_bit(MHI_WWAN_DL_CAP, &mhiwwan->flags);
	if (mhi_dev->ul_chan)
		set_bit(MHI_WWAN_UL_CAP, &mhiwwan->flags);
	if (id->driver_data == WWAN_PORT_QMI)
		set_bit(MHI_WWAN_SEND_DTR, &mhiwwan->flags);

	dev_set_drvdata(&mhi_dev->dev, mhiwwan);

	if (id->driver_data == WWAN_PORT_UNKNOWN) {
		ret = mhi_prepare_for_transfer(mhi_dev);
		if (ret) {
			kfree(mhiwwan);
			return ret;
		}
		mhiwwan->rx_budget = mhi_get_free_desc_count(mhi_dev,
							     DMA_FROM_DEVICE);
		if (test_bit(MHI_WWAN_DL_CAP, &mhiwwan->flags)) {
			set_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags);
			mhi_wwan_ctrl_refill_work(&mhiwwan->rx_refill);
		}
		mutex_lock(&mhi_ip_ctrl_lock);
		list_add_tail(&mhiwwan->ctrl_node, &mhi_ip_ctrl_list);
		mutex_unlock(&mhi_ip_ctrl_lock);
		return 0;
	}

	/* Register as a wwan port, id->driver_data contains wwan port type */
	port = wwan_create_port(&cntrl->mhi_dev->dev, id->driver_data,
				&wwan_pops, NULL, mhiwwan);
	if (IS_ERR(port)) {
		kfree(mhiwwan);
		return PTR_ERR(port);
	}

	mhiwwan->wwan_port = port;

	return 0;
};

static void mhi_wwan_ctrl_remove(struct mhi_device *mhi_dev)
{
	struct mhi_wwan_dev *mhiwwan = dev_get_drvdata(&mhi_dev->dev);

	if (!mhiwwan->wwan_port) {
		mutex_lock(&mhi_ip_ctrl_lock);
		list_del_init(&mhiwwan->ctrl_node);
		mutex_unlock(&mhi_ip_ctrl_lock);

		spin_lock_bh(&mhiwwan->rx_lock);
		clear_bit(MHI_WWAN_RX_REFILL, &mhiwwan->flags);
		spin_unlock_bh(&mhiwwan->rx_lock);

		cancel_work_sync(&mhiwwan->rx_refill);
		mhi_unprepare_from_transfer(mhi_dev);
		kfree(mhiwwan);
		return;
	}

	wwan_remove_port(mhiwwan->wwan_port);
	kfree(mhiwwan);
}

static const struct mhi_device_id mhi_wwan_ctrl_match_table[] = {
	{ .chan = "DUN", .driver_data = WWAN_PORT_AT },
	{ .chan = "DUN2", .driver_data = WWAN_PORT_AT },
	{ .chan = "MBIM", .driver_data = WWAN_PORT_MBIM },
	{ .chan = "QMI", .driver_data = WWAN_PORT_QMI },
	{ .chan = "DIAG", .driver_data = WWAN_PORT_QCDM },
	{ .chan = "FIREHOSE", .driver_data = WWAN_PORT_FIREHOSE },
	{ .chan = "SAHARA", .driver_data = WWAN_PORT_SAHARA },
	{ .chan = "EFS", .driver_data = WWAN_PORT_SAHARA },
	{ .chan = "IP_CTRL", .driver_data = WWAN_PORT_UNKNOWN },
	{},
};
MODULE_DEVICE_TABLE(mhi, mhi_wwan_ctrl_match_table);

static struct mhi_driver mhi_wwan_ctrl_driver = {
	.id_table = mhi_wwan_ctrl_match_table,
	.remove = mhi_wwan_ctrl_remove,
	.probe = mhi_wwan_ctrl_probe,
	.ul_xfer_cb = mhi_ul_xfer_cb,
	.dl_xfer_cb = mhi_dl_xfer_cb,
	.driver = {
		.name = "mhi_wwan_ctrl",
	},
};

module_mhi_driver(mhi_wwan_ctrl_driver);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("MHI WWAN CTRL Driver");
MODULE_AUTHOR("Loic Poulain <loic.poulain@linaro.org>");
