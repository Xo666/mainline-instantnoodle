/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __QRTR_H_
#define __QRTR_H_

#include <linux/types.h>

struct sk_buff;

/* endpoint node id auto assignment */
#define QRTR_EP_NID_AUTO (-1)

/**
 * struct qrtr_endpoint - endpoint handle
 * @xmit: Callback for outgoing packets
 *
 * The socket buffer passed to the xmit function becomes owned by the endpoint
 * driver.  As such, when the driver is done with the buffer, it should
 * call kfree_skb() on failure, or consume_skb() on success.
 */
struct qrtr_endpoint {
	int (*xmit)(struct qrtr_endpoint *ep, struct sk_buff *skb);
	/* private: not for endpoint use */
	struct qrtr_node *node;
};

int qrtr_endpoint_register(struct qrtr_endpoint *ep, unsigned int nid);

void qrtr_endpoint_unregister(struct qrtr_endpoint *ep);

int qrtr_endpoint_post(struct qrtr_endpoint *ep, const void *data, size_t len);

/* Data for a service by its name. Same number as QRTR_TYPE_EXIT, which only
 * the control port gets.
 */
#define QRTR_TYPE_DATA_NAME 8

/* Fixed by Qualcomm's firmware: the audio DSP, and a modem behind PCIe */
#define QRTR_NODE_EXT_ROUTER 2
#define QRTR_NODE_EXT_MODEM 3
#define QRTR_NODE_ADSP 5

/**
 * qrtr_forward_peer() - whose messages the host passes on to a node
 * @nid: node id
 *
 * The audio DSP and a modem in a chip of its own set up a call's voice stream
 * with each other. They have no link, so their messages go through the host.
 *
 * Return: the other node's id, 0 if there is none
 */
static inline unsigned int qrtr_forward_peer(unsigned int nid)
{
	if (nid == QRTR_NODE_EXT_MODEM)
		return QRTR_NODE_ADSP;
	if (nid == QRTR_NODE_ADSP)
		return QRTR_NODE_EXT_MODEM;
	return 0;
}

bool qrtr_same_endpoint(unsigned int nid1, unsigned int nid2);

int qrtr_ns_init(void);

void qrtr_ns_remove(void);

#endif
