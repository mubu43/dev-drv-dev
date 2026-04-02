/*
 * vnic.c - Virtual Network Interface Card (Dummy NIC) Driver
 *
 * Creates a virtual network interface (vnic0) that behaves like a real NIC.
 * It can be assigned an IP address, send/receive packets, and integrates
 * with the full Linux networking stack.
 *
 * Modes of operation:
 *   - BLACKHOLE: Silently drops all transmitted packets (default)
 *   - ECHO:      Swaps src/dst and sends packets back to self
 *   - MONITOR:   Logs packet info and drops
 *
 * Works on any Linux system including QEMU VMs — no physical hardware needed.
 * The interface shows up in `ip link` and `ifconfig` like a real NIC.
 *
 * Interface: vnic0
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/skbuff.h>
#include <linux/ip.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/icmp.h>
#include <linux/in.h>
#include <linux/ethtool.h>
#include <linux/version.h>

#define DRIVER_NAME    "vnic"
#define INTERFACE_NAME "vnic0"

/* Operating modes */
enum vnic_mode {
	VNIC_MODE_BLACKHOLE = 0,  /* Drop all TX packets */
	VNIC_MODE_ECHO = 1,       /* Echo packets back (swap src/dst) */
	VNIC_MODE_MONITOR = 2,    /* Log packet details, then drop */
};

/* Per-device private data */
struct vnic_priv {
	struct net_device_stats stats;
	enum vnic_mode mode;
	unsigned long tx_packets_total;
	unsigned long rx_packets_total;
	unsigned long tx_bytes_total;
	unsigned long rx_bytes_total;
	unsigned long dropped_total;
};

static struct net_device *vnic_dev;

/* Module parameter for default mode */
static int default_mode = VNIC_MODE_BLACKHOLE;
module_param(default_mode, int, 0644);
MODULE_PARM_DESC(default_mode, "0=blackhole, 1=echo, 2=monitor (default: 0)");

/*
 * vnic_open - Called when the interface is brought up (ip link set vnic0 up)
 *
 * In a real NIC driver, this would:
 *   - Enable hardware interrupts
 *   - Start DMA engines
 *   - Allocate RX buffers
 */
static int vnic_open(struct net_device *dev)
{
	pr_info("vnic: interface %s brought up\n", dev->name);

	/* Tell the kernel we're ready to accept packets */
	netif_start_queue(dev);

	return 0;
}

/*
 * vnic_stop - Called when the interface is brought down (ip link set vnic0 down)
 *
 * In a real NIC driver, this would:
 *   - Disable interrupts
 *   - Stop DMA
 *   - Free RX buffers
 */
static int vnic_stop(struct net_device *dev)
{
	pr_info("vnic: interface %s brought down\n", dev->name);

	/* Tell the kernel to stop sending us packets */
	netif_stop_queue(dev);

	return 0;
}

/*
 * log_packet - Print packet details for MONITOR mode
 */
static void log_packet(struct sk_buff *skb, const char *direction)
{
	struct iphdr *iph;
	const char *proto_name;

	if (skb->protocol != htons(ETH_P_IP))  {
		pr_info("vnic: [%s] non-IP packet (proto=0x%04x, len=%u)\n",
			direction, ntohs(skb->protocol), skb->len);
		return;
	}

	iph = ip_hdr(skb);
	switch (iph->protocol) {
	case IPPROTO_TCP:  proto_name = "TCP";  break;
	case IPPROTO_UDP:  proto_name = "UDP";  break;
	case IPPROTO_ICMP: proto_name = "ICMP"; break;
	default:           proto_name = "OTHER"; break;
	}

	pr_info("vnic: [%s] %s %pI4 -> %pI4 (len=%u, ttl=%u)\n",
		direction, proto_name,
		&iph->saddr, &iph->daddr,
		ntohs(iph->tot_len), iph->ttl);
}

/*
 * vnic_echo_packet - Create an echo response by swapping src/dst
 *
 * This simulates receiving a response packet. We:
 *   1. Clone the outgoing SKB
 *   2. Swap Ethernet src/dst MAC addresses
 *   3. Swap IP src/dst addresses
 *   4. Fix up the SKB metadata
 *   5. Pass it up to the network stack as a "received" packet
 */
static void vnic_echo_packet(struct sk_buff *skb, struct net_device *dev)
{
	struct sk_buff *rx_skb;
	struct ethhdr *eth;
	struct iphdr *iph;
	unsigned char tmp_mac[ETH_ALEN];
	__be32 tmp_ip;
	struct vnic_priv *priv = netdev_priv(dev);

	/* Clone the SKB for "receiving" */
	rx_skb = skb_copy(skb, GFP_ATOMIC);
	if (!rx_skb) {
		priv->stats.rx_dropped++;
		return;
	}

	/* Swap Ethernet addresses */
	eth = eth_hdr(rx_skb);
	memcpy(tmp_mac, eth->h_dest, ETH_ALEN);
	memcpy(eth->h_dest, eth->h_source, ETH_ALEN);
	memcpy(eth->h_source, tmp_mac, ETH_ALEN);

	/* Swap IP addresses (if it's an IP packet) */
	if (rx_skb->protocol == htons(ETH_P_IP)) {
		/* Reset the network header and get IP header */
		skb_reset_network_header(rx_skb);
		iph = ip_hdr(rx_skb);

		tmp_ip = iph->saddr;
		iph->saddr = iph->daddr;
		iph->daddr = tmp_ip;

		/* Recalculate IP checksum */
		iph->check = 0;
		iph->check = ip_fast_csum((unsigned char *)iph, iph->ihl);
	}

	/* Set up the SKB as a received packet */
	rx_skb->dev = dev;
	rx_skb->protocol = eth_type_trans(rx_skb, dev);
	rx_skb->ip_summed = CHECKSUM_UNNECESSARY;  /* We trust our own data */

	/* Update RX statistics */
	priv->stats.rx_packets++;
	priv->stats.rx_bytes += rx_skb->len;
	priv->rx_packets_total++;
	priv->rx_bytes_total += rx_skb->len;

	/* Pass the packet up to the network stack */
	netif_rx(rx_skb);
}

/*
 * vnic_start_xmit - Called by the kernel to transmit a packet
 *
 * This is the most important function in a network driver.
 * In a real NIC driver, this would:
 *   - Map the SKB data into a DMA buffer
 *   - Write the buffer address to the NIC's TX descriptor ring
 *   - Ring the TX doorbell
 *
 * We simulate different behaviors based on the current mode.
 *
 * @skb: Socket buffer containing the packet to transmit
 * @dev: Our network device
 *
 * Return: NETDEV_TX_OK always (we consumed the SKB)
 */
static netdev_tx_t vnic_start_xmit(struct sk_buff *skb,
				     struct net_device *dev)
{
	struct vnic_priv *priv = netdev_priv(dev);

	/* Update TX statistics */
	priv->stats.tx_packets++;
	priv->stats.tx_bytes += skb->len;
	priv->tx_packets_total++;
	priv->tx_bytes_total += skb->len;

	switch (priv->mode) {
	case VNIC_MODE_ECHO:
		vnic_echo_packet(skb, dev);
		break;

	case VNIC_MODE_MONITOR:
		log_packet(skb, "TX");
		break;

	case VNIC_MODE_BLACKHOLE:
	default:
		/* Silently drop */
		break;
	}

	/* Free the original SKB — we've "transmitted" it */
	dev_kfree_skb(skb);

	return NETDEV_TX_OK;
}

/*
 * vnic_get_stats - Return network statistics
 *
 * Called by the kernel when user runs `ip -s link show vnic0`
 * or reads /proc/net/dev.
 */
static struct net_device_stats *vnic_get_stats(struct net_device *dev)
{
	struct vnic_priv *priv = netdev_priv(dev);
	return &priv->stats;
}

/*
 * vnic_set_mac_address - Allow changing the MAC address
 */
static int vnic_set_mac_address(struct net_device *dev, void *addr)
{
	struct sockaddr *sa = addr;

	if (!is_valid_ether_addr(sa->sa_data))
		return -EADDRNOTAVAIL;

	eth_hw_addr_set(dev, sa->sa_data);
	pr_info("vnic: MAC address changed to %pM\n", dev->dev_addr);
	return 0;
}

/*
 * vnic_change_mtu - Allow MTU changes
 */
static int vnic_change_mtu(struct net_device *dev, int new_mtu)
{
	if (new_mtu < 68 || new_mtu > 9000)
		return -EINVAL;

	WRITE_ONCE(dev->mtu, new_mtu);
	pr_info("vnic: MTU changed to %d\n", new_mtu);
	return 0;
}

/* Network device operations */
static const struct net_device_ops vnic_netdev_ops = {
	.ndo_open        = vnic_open,
	.ndo_stop        = vnic_stop,
	.ndo_start_xmit  = vnic_start_xmit,
	.ndo_get_stats   = vnic_get_stats,
	.ndo_set_mac_address = vnic_set_mac_address,
	.ndo_change_mtu  = vnic_change_mtu,
};

/* ===== Sysfs Attributes for the Network Device ===== */

/*
 * Access sysfs attrs at:
 * /sys/class/net/vnic0/vnic_mode
 * /sys/class/net/vnic0/vnic_stats
 */

static ssize_t vnic_mode_show(struct device *d,
			       struct device_attribute *attr, char *buf)
{
	struct net_device *dev = to_net_dev(d);
	struct vnic_priv *priv = netdev_priv(dev);
	const char *mode_str;

	switch (priv->mode) {
	case VNIC_MODE_BLACKHOLE: mode_str = "blackhole"; break;
	case VNIC_MODE_ECHO:      mode_str = "echo"; break;
	case VNIC_MODE_MONITOR:   mode_str = "monitor"; break;
	default:                  mode_str = "unknown"; break;
	}

	return sysfs_emit(buf, "%s\n", mode_str);
}

static ssize_t vnic_mode_store(struct device *d,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct net_device *dev = to_net_dev(d);
	struct vnic_priv *priv = netdev_priv(dev);

	if (sysfs_streq(buf, "blackhole"))
		priv->mode = VNIC_MODE_BLACKHOLE;
	else if (sysfs_streq(buf, "echo"))
		priv->mode = VNIC_MODE_ECHO;
	else if (sysfs_streq(buf, "monitor"))
		priv->mode = VNIC_MODE_MONITOR;
	else
		return -EINVAL;

	pr_info("vnic: mode changed to %.*s\n", (int)count - 1, buf);
	return count;
}
static DEVICE_ATTR_RW(vnic_mode);

static ssize_t vnic_stats_show(struct device *d,
				struct device_attribute *attr, char *buf)
{
	struct net_device *dev = to_net_dev(d);
	struct vnic_priv *priv = netdev_priv(dev);

	return sysfs_emit(buf,
		"tx_packets=%lu\ntx_bytes=%lu\nrx_packets=%lu\n"
		"rx_bytes=%lu\ndropped=%lu\n",
		priv->tx_packets_total, priv->tx_bytes_total,
		priv->rx_packets_total, priv->rx_bytes_total,
		priv->dropped_total);
}
static DEVICE_ATTR_RO(vnic_stats);

static struct attribute *vnic_sysfs_attrs[] = {
	&dev_attr_vnic_mode.attr,
	&dev_attr_vnic_stats.attr,
	NULL,
};

static const struct attribute_group vnic_sysfs_group = {
	.attrs = vnic_sysfs_attrs,
};

/*
 * vnic_setup - Called during alloc_netdev to initialize the device
 *
 * Sets up default values and capabilities for our virtual NIC.
 */
static void vnic_setup(struct net_device *dev)
{
	struct vnic_priv *priv;

	/* Use standard Ethernet defaults (MTU, header length, etc.) */
	ether_setup(dev);

	/* Set our operations */
	dev->netdev_ops = &vnic_netdev_ops;

	/* Generate a random MAC address */
	eth_hw_addr_random(dev);

	/* Set device flags */
	dev->flags |= IFF_NOARP;          /* No ARP needed (virtual device) */
	dev->features |= NETIF_F_HW_CSUM; /* We "support" hw checksum */

	/* Min/Max MTU */
	dev->min_mtu = 68;
	dev->max_mtu = 9000;  /* Jumbo frames */

	/* Initialize private data */
	priv = netdev_priv(dev);
	memset(priv, 0, sizeof(struct vnic_priv));
	priv->mode = default_mode;
}

static int __init vnic_init(void)
{
	int ret;

	/* Allocate the network device + private data */
	vnic_dev = alloc_netdev(sizeof(struct vnic_priv),
				INTERFACE_NAME, NET_NAME_UNKNOWN,
				vnic_setup);
	if (!vnic_dev) {
		pr_err("vnic: failed to allocate net_device\n");
		return -ENOMEM;
	}

	/* Register with the networking stack */
	ret = register_netdev(vnic_dev);
	if (ret) {
		pr_err("vnic: failed to register net_device (err=%d)\n", ret);
		free_netdev(vnic_dev);
		return ret;
	}

	/* Create sysfs attributes */
	ret = sysfs_create_group(&vnic_dev->dev.kobj, &vnic_sysfs_group);
	if (ret)
		pr_warn("vnic: failed to create sysfs group\n");

	pr_info("vnic: virtual NIC '%s' registered (MAC=%pM)\n",
		vnic_dev->name, vnic_dev->dev_addr);
	pr_info("vnic: mode=%d (0=blackhole, 1=echo, 2=monitor)\n",
		default_mode);

	return 0;
}

static void __exit vnic_exit(void)
{
	sysfs_remove_group(&vnic_dev->dev.kobj, &vnic_sysfs_group);
	unregister_netdev(vnic_dev);
	free_netdev(vnic_dev);
	pr_info("vnic: virtual NIC unregistered\n");
}

module_init(vnic_init);
module_exit(vnic_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Device Driver Learner");
MODULE_DESCRIPTION("Virtual network interface driver (dummy NIC) with echo/monitor modes");
MODULE_VERSION("1.0");
