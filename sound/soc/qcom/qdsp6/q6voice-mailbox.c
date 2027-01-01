// SPDX-License-Identifier: GPL-2.0
/*
 * Voice packets between the DSP and a modem behind PCIe.
 *
 * An SDX55M next to an SM8250 has no memory in common with the DSP. The DSP
 * gets a piece of the host's memory, with its own address of it and the
 * modem's, and tells the modem where to put the voice packets of a call. The
 * link has to stay up while a call runs.
 */

#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include "q6mvm.h"
#include "q6voice-mailbox.h"

#define PCI_DEVICE_ID_QCOM_SDX55	0x0306
#define SID_MASK			0xf

struct q6voice_mailbox {
	struct device *dev;
	struct notifier_block nb;
	struct pci_dev *modem;
	phys_addr_t phys;
	u32 size;
	dma_addr_t adsp_iova;
	dma_addr_t pcie_iova;
	u64 sid;
	bool ready;
};

/* Protects the_mailbox and its modem */
static DEFINE_MUTEX(mailbox_lock);
static struct q6voice_mailbox *the_mailbox;
static struct pci_dev *mailbox_held;

static void mailbox_attach(struct q6voice_mailbox *m, struct pci_dev *pdev)
{
	int ret;

	if (m->modem)
		return;

	m->pcie_iova = dma_map_resource(&pdev->dev, m->phys, m->size,
					DMA_BIDIRECTIONAL, 0);
	if (dma_mapping_error(&pdev->dev, m->pcie_iova)) {
		dev_err(m->dev, "cannot map the mailbox for the modem\n");
		return;
	}
	m->modem = pci_dev_get(pdev);

	ret = q6mvm_set_mailbox(m->adsp_iova | m->sid << 32, m->pcie_iova,
				m->size);
	m->ready = !ret;
	if (ret)
		dev_err(m->dev, "cannot set the mailbox: %d\n", ret);
	else
		dev_dbg(m->dev, "voice mailbox set\n");
}

static void mailbox_detach(struct q6voice_mailbox *m)
{
	if (!m->modem)
		return;

	dma_unmap_resource(&m->modem->dev, m->pcie_iova, m->size,
			   DMA_BIDIRECTIONAL, 0);
	pci_dev_put(m->modem);
	m->modem = NULL;
	m->ready = false;
}

static bool mailbox_is_modem(struct pci_dev *pdev)
{
	return pdev->vendor == PCI_VENDOR_ID_QCOM &&
	       pdev->device == PCI_DEVICE_ID_QCOM_SDX55;
}

static int mailbox_pci_event(struct notifier_block *nb, unsigned long event,
			     void *data)
{
	struct q6voice_mailbox *m = container_of(nb, struct q6voice_mailbox, nb);
	struct pci_dev *pdev = to_pci_dev(data);

	if (!mailbox_is_modem(pdev))
		return NOTIFY_DONE;

	mutex_lock(&mailbox_lock);
	if (event == BUS_NOTIFY_BOUND_DRIVER)
		mailbox_attach(m, pdev);
	else if (event == BUS_NOTIFY_UNBIND_DRIVER && m->modem == pdev)
		mailbox_detach(m);
	mutex_unlock(&mailbox_lock);

	return NOTIFY_OK;
}

/**
 * q6voice_mailbox_get() - keep the modem's link up for a call
 *
 * Return: 0 on success or with a modem that needs no mailbox
 */
int q6voice_mailbox_get(void)
{
	int ret = 0;

	mutex_lock(&mailbox_lock);
	if (the_mailbox && !mailbox_held) {
		if (!the_mailbox->ready) {
			ret = -ENODEV;
			goto out;
		}

		ret = pm_runtime_resume_and_get(&the_mailbox->modem->dev);
		if (ret)
			goto out;
		mailbox_held = pci_dev_get(the_mailbox->modem);
	}
out:
	mutex_unlock(&mailbox_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(q6voice_mailbox_get);

void q6voice_mailbox_put(void)
{
	mutex_lock(&mailbox_lock);
	if (mailbox_held) {
		pm_runtime_mark_last_busy(&mailbox_held->dev);
		pm_runtime_put_autosuspend(&mailbox_held->dev);
		pci_dev_put(mailbox_held);
		mailbox_held = NULL;
	}
	mutex_unlock(&mailbox_lock);
}
EXPORT_SYMBOL_GPL(q6voice_mailbox_put);

static int q6voice_mailbox_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct of_phandle_args args;
	struct q6voice_mailbox *m;
	struct reserved_mem *rmem;
	struct pci_dev *modem;
	struct device_node *np;
	void *va;
	int ret;

	m = devm_kzalloc(dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;

	np = of_parse_phandle(dev->of_node, "memory-region", 0);
	rmem = np ? of_reserved_mem_lookup(np) : NULL;
	of_node_put(np);
	if (!rmem)
		return dev_err_probe(dev, -EINVAL, "no memory-region\n");

	m->dev = dev;
	m->phys = rmem->base;
	m->size = rmem->size;

	/* The DSP wants its stream ID above the address, as for q6asm */
	ret = of_parse_phandle_with_fixed_args(dev->of_node, "iommus", 2, 0, &args);
	if (ret)
		return dev_err_probe(dev, ret, "no iommus\n");
	of_node_put(args.np);
	m->sid = args.args[0] & SID_MASK;

	va = memremap(m->phys, m->size, MEMREMAP_WC);
	if (!va)
		return -ENOMEM;
	memset(va, 0, m->size);
	memunmap(va);

	m->adsp_iova = dma_map_resource(dev, m->phys, m->size,
					DMA_BIDIRECTIONAL, 0);
	if (dma_mapping_error(dev, m->adsp_iova))
		return dev_err_probe(dev, -EIO, "cannot map the mailbox\n");

	platform_set_drvdata(pdev, m);

	mutex_lock(&mailbox_lock);
	the_mailbox = m;
	mutex_unlock(&mailbox_lock);

	m->nb.notifier_call = mailbox_pci_event;
	ret = bus_register_notifier(&pci_bus_type, &m->nb);
	if (ret)
		goto err_unmap;

	/* The modem may have been there first */
	modem = pci_get_device(PCI_VENDOR_ID_QCOM, PCI_DEVICE_ID_QCOM_SDX55, NULL);
	if (modem) {
		device_lock(&modem->dev);
		mutex_lock(&mailbox_lock);
		if (modem->dev.driver)
			mailbox_attach(m, modem);
		mutex_unlock(&mailbox_lock);
		device_unlock(&modem->dev);
		pci_dev_put(modem);
	}

	return 0;

err_unmap:
	mutex_lock(&mailbox_lock);
	the_mailbox = NULL;
	mutex_unlock(&mailbox_lock);
	dma_unmap_resource(dev, m->adsp_iova, m->size, DMA_BIDIRECTIONAL, 0);
	return ret;
}

static void q6voice_mailbox_remove(struct platform_device *pdev)
{
	struct q6voice_mailbox *m = platform_get_drvdata(pdev);

	bus_unregister_notifier(&pci_bus_type, &m->nb);

	mutex_lock(&mailbox_lock);
	the_mailbox = NULL;
	mailbox_detach(m);
	mutex_unlock(&mailbox_lock);

	dma_unmap_resource(&pdev->dev, m->adsp_iova, m->size,
			   DMA_BIDIRECTIONAL, 0);
}

static const struct of_device_id q6voice_mailbox_of_match[] = {
	{ .compatible = "qcom,q6voice-mailbox" },
	{},
};
MODULE_DEVICE_TABLE(of, q6voice_mailbox_of_match);

static struct platform_driver q6voice_mailbox_driver = {
	.probe = q6voice_mailbox_probe,
	.remove = q6voice_mailbox_remove,
	.driver = {
		.name = "q6voice-mailbox",
		.of_match_table = q6voice_mailbox_of_match,
	},
};
module_platform_driver(q6voice_mailbox_driver);

MODULE_DESCRIPTION("Q6Voice mailbox for a modem behind PCIe");
MODULE_LICENSE("GPL");
