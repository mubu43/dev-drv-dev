# Project 8: Virtual Network Driver (Dummy NIC)

## Overview

This driver creates a fully functional **virtual network interface** (`vnic0`) that
integrates with the Linux networking stack. It shows up in `ip link`, can be assigned
an IP address, handles real packets, and maintains traffic statistics — exactly like
a real NIC driver, but without any hardware.

Three operating modes let you explore different packet-handling patterns:
- **Blackhole**: Drops all outgoing packets silently (like `/dev/null` for networks)
- **Echo**: Swaps source/destination and sends packets back (responds to pings!)
- **Monitor**: Logs every packet's protocol, addresses, and size

**Works perfectly in QEMU VMs** — this is a software-only driver.

### What You'll Learn

- The `net_device` structure and `net_device_ops` interface
- Socket buffers (`sk_buff` / `skb`) — the kernel's packet data structure
- Packet transmission (`ndo_start_xmit`) and reception (`netif_rx`)
- Ethernet frame structure and IP headers
- Network statistics and how `ip -s link` reads them
- How `ip link set up/down` maps to driver callbacks
- MAC address and MTU management

## Architecture

```
┌──────────────────────────────────────────────────────────────┐
│                     User Space                               │
│                                                              │
│  ping 10.0.99.1              ip link show vnic0              │
│       │                           │                          │
└───────┼───────────────────────────┼──────────────────────────┘
        │ socket / sendmsg          │ netlink
        ▼                           ▼
┌──────────────────────────────────────────────────────────────┐
│                  Linux Network Stack                         │
│                                                              │
│  Routing → ARP → IP → TCP/UDP → Socket                      │
│       │                           ▲                          │
│       │ ndo_start_xmit           │ netif_rx                 │
│       ▼                           │                          │
│  ┌────────────────────────────────────────────────────────┐  │
│  │                    vnic.ko                              │  │
│  │                                                        │  │
│  │  TX path:                    Echo path:                │  │
│  │    skb arrives              skb_copy → swap addrs     │  │
│  │    → update stats            → netif_rx (as RX)       │  │
│  │    → mode action                                      │  │
│  │    → dev_kfree_skb                                    │  │
│  │                                                        │  │
│  │  Stats ─── /sys/class/net/vnic0/vnic_stats            │  │
│  │  Mode  ─── /sys/class/net/vnic0/vnic_mode             │  │
│  └────────────────────────────────────────────────────────┘  │
└──────────────────────────────────────────────────────────────┘
```

## Files

| File          | Purpose                                        |
|---------------|------------------------------------------------|
| `vnic.c`      | Kernel module — full virtual NIC implementation |
| `Makefile`    | Build + setup/status targets                    |
| `test_vnic.c` | Automated test: all modes + config changes      |

## Prerequisites

```bash
sudo apt install linux-headers-$(uname -r) build-essential  # Debian/Ubuntu
```

## Building

```bash
make             # Build kernel module
make test_app    # Build test program
```

## Quick Start

```bash
# Load with echo mode (most fun — responds to pings!)
sudo insmod vnic.ko default_mode=1

# Assign IP and bring up
sudo ip addr add 10.0.99.1/24 dev vnic0
sudo ip link set vnic0 up

# Or use the convenience target:
make setup

# Ping yourself through the virtual NIC!
ping -c 3 10.0.99.1

# Check stats
ip -s link show vnic0

# Switch to monitor mode and watch packets
echo monitor | sudo tee /sys/class/net/vnic0/vnic_mode
ping -c 1 10.0.99.2
sudo dmesg | tail -5

# Unload
sudo ip link set vnic0 down
sudo rmmod vnic
```

## Testing

### Automated Test

```bash
sudo ./test_vnic
```

Tests all three modes, MTU changes, MAC address changes, and statistics.

### Mode Switching

```bash
# Switch modes at runtime
echo blackhole | sudo tee /sys/class/net/vnic0/vnic_mode
echo echo      | sudo tee /sys/class/net/vnic0/vnic_mode
echo monitor   | sudo tee /sys/class/net/vnic0/vnic_mode

# Check current mode
cat /sys/class/net/vnic0/vnic_mode
```

### Echo Mode Demo

```bash
# Load in echo mode
sudo insmod vnic.ko default_mode=1
make setup

# Ping — you'll get responses!
ping -c 5 10.0.99.1

# The echo mode swaps src/dst in the packet and feeds it back
# to the network stack as a "received" packet.
```

### Monitor Mode Demo

```bash
echo monitor | sudo tee /sys/class/net/vnic0/vnic_mode

# In another terminal, watch the log:
sudo dmesg -w

# Generate traffic:
ping -c 3 10.0.99.2

# You'll see:
# vnic: [TX] ICMP 10.0.99.1 -> 10.0.99.2 (len=84, ttl=64)
```

## Key Concepts Explained

### net_device — The Network Device

Every network interface in Linux is represented by a `struct net_device`. It's the
network equivalent of `struct cdev` for character devices:

```c
struct net_device *dev = alloc_netdev(sizeof(struct my_priv),
                                      "mynic%d",         /* Name pattern */
                                      NET_NAME_UNKNOWN,
                                      my_setup);         /* Init function */
register_netdev(dev);
```

Key fields:
- `dev->name` — Interface name (e.g., "vnic0")
- `dev->dev_addr` — MAC address (6 bytes)
- `dev->mtu` — Maximum transmission unit
- `dev->flags` — IFF_UP, IFF_NOARP, etc.
- `netdev_priv(dev)` — Your private data (allocated along with net_device)

### sk_buff (Socket Buffer) — The Packet

`struct sk_buff` is the most important data structure in Linux networking.
Every packet — whether being transmitted, received, or forwarded — lives in
an skb:

```
┌──────────────────────────────────────┐
│  sk_buff (metadata)                  │
│    .dev       = which interface      │
│    .protocol  = ETH_P_IP / ETH_P_ARP│
│    .len       = data length          │
│    .data      → pointer to data      │
│    .head      → start of buffer      │
│    .tail      → end of data          │
│    .end       → end of buffer        │
└──────────────────┬───────────────────┘
                   │
                   ▼
┌──────────────────────────────────────┐
│  Packet Data Buffer                  │
│  [Ethernet Hdr][IP Hdr][TCP Hdr][Data│
│  ▲             ▲       ▲        ▲    │
│  eth_hdr()  ip_hdr()  tcp_hdr() data │
└──────────────────────────────────────┘
```

Common operations:
```c
skb_copy(skb, GFP_ATOMIC)    /* Clone a packet */
dev_kfree_skb(skb)           /* Free after TX */
eth_hdr(skb)                 /* Get Ethernet header */
ip_hdr(skb)                  /* Get IP header */
skb->protocol                /* Ethernet protocol (ETH_P_IP, etc.) */
```

### The TX Path (ndo_start_xmit)

This is the most critical function in any NIC driver. The kernel calls it when
a packet needs to be transmitted:

```c
static netdev_tx_t my_xmit(struct sk_buff *skb, struct net_device *dev)
{
    /* Real driver would:
     * 1. Map skb data to DMA address
     * 2. Fill TX descriptor
     * 3. Ring TX doorbell
     * 4. Free skb in TX completion interrupt
     */

    /* We just count it and free */
    dev->stats.tx_packets++;
    dev->stats.tx_bytes += skb->len;
    dev_kfree_skb(skb);
    return NETDEV_TX_OK;
}
```

**Return values**:
- `NETDEV_TX_OK` — We handled the skb (freed or will free later)
- `NETDEV_TX_BUSY` — Can't transmit right now (queue is full)

### The RX Path (netif_rx)

To "receive" a packet, create or modify an skb and pass it up:

```c
/* Set up the skb as incoming */
skb->dev = dev;
skb->protocol = eth_type_trans(skb, dev);  /* Parse Ethernet type */
skb->ip_summed = CHECKSUM_UNNECESSARY;

/* Pass to network stack */
netif_rx(skb);
```

`eth_type_trans()` does two things:
1. Determines the protocol (IPv4, ARP, etc.) from the Ethernet header
2. Pulls the Ethernet header off (advances `skb->data` by 14 bytes)

### Queue Management

```c
netif_start_queue(dev);  /* Allow TX — called in ndo_open */
netif_stop_queue(dev);   /* Stop TX — called in ndo_stop or when HW queue full */
netif_wake_queue(dev);   /* Resume TX — called in TX completion interrupt */
```

A real driver stops the queue when the hardware TX ring is full, and wakes
it when the TX completion interrupt frees ring entries.

### Network Statistics

The kernel reads `ndo_get_stats()` for tools like `ip -s link show`:

```bash
$ ip -s link show vnic0
    RX: bytes  packets  errors  dropped
    1234       10       0       0
    TX: bytes  packets  errors  dropped
    5678       20       0       0
```

### Ethernet Frame Format

```
┌──────────────────────────────────────────────────────┐
│ Dst MAC (6) │ Src MAC (6) │ Type (2) │ Payload │ FCS │
│ ff:ff:ff... │ 02:ab:cd... │ 0x0800   │ IP pkt  │     │
└──────────────────────────────────────────────────────┘
                              │
                    ETH_P_IP = 0x0800
                    ETH_P_ARP = 0x0806
                    ETH_P_IPV6 = 0x86DD
```

## QEMU-Specific Notes

Everything in this driver works out-of-the-box in a QEMU VM:

```bash
# If developing in QEMU, the module builds against the guest kernel:
make    # Uses guest's /lib/modules/$(uname -r)/build

# The virtual NIC is completely independent of QEMU's emulated hardware.
# It creates its own software interface — no PCI, no MMIO, no passthrough.
```

You can even use this driver alongside QEMU's virtio-net or e1000:
```bash
# Your VM might have:
#   eth0  - QEMU's virtio-net (for internet access)
#   vnic0 - Our virtual NIC (for learning)
ip link show
```

## Debugging Tips

```bash
# Watch kernel messages
sudo dmesg -w

# Interface status
ip link show vnic0
ip addr show vnic0
ip -s link show vnic0

# Watch packets with tcpdump (monitor/echo modes)
sudo tcpdump -i vnic0 -n

# Check routing table
ip route show dev vnic0

# Sysfs info
ls /sys/class/net/vnic0/
cat /sys/class/net/vnic0/vnic_mode
cat /sys/class/net/vnic0/vnic_stats
cat /sys/class/net/vnic0/address
cat /sys/class/net/vnic0/mtu
```

## Common Pitfalls

1. **Freeing skb twice**: `dev_kfree_skb()` must be called exactly once per
   transmitted skb. If you call `netif_rx()` with the same skb, the stack
   will free it — don't free it yourself. Clone with `skb_copy()` first.

2. **Forgetting `eth_type_trans` on RX**: Without this, the packet's protocol
   field won't be set correctly and the stack will drop it.

3. **Using GFP_KERNEL in xmit**: `ndo_start_xmit` can be called from softirq
   context. Use `GFP_ATOMIC` for any allocations.

4. **Not calling `netif_stop_queue` on close**: If you don't stop the queue,
   the stack may keep trying to send packets to a downed interface.

5. **Missing `IFF_NOARP`**: Without this flag on a virtual device, the kernel
   will try ARP resolution for every destination — which will fail since there's
   no real network.

## Exercises

1. **Add packet filtering** — Implement a mode that only forwards packets
   matching certain criteria (like a simple firewall)

2. **Add packet modification** — Create a mode that modifies packets in transit
   (e.g., rewrite TTL, add a header, etc.)

3. **Implement NAPI** — Replace `netif_rx()` with NAPI polling
   (`napi_schedule` / `napi_gro_receive`) for high-throughput packet processing

4. **Add a TX completion simulation** — Use a timer to simulate asynchronous
   TX completion (like a real DMA engine), including `netif_stop_queue` /
   `netif_wake_queue`

5. **Create multiple interfaces** — Extend the driver to create `vnic0`,
   `vnic1`, etc., and implement packet forwarding between them (like a virtual
   switch)

6. **Add ethtool support** — Implement `struct ethtool_ops` so that
   `ethtool vnic0` shows driver info, link status, and statistics

## Next Steps

Congratulations on completing Level 3! You now understand:
- The hardware interrupt handling pipeline (top half → tasklet → workqueue)
- The Linux networking stack from the driver's perspective
- Packet construction and injection with sk_buff

Proceed to **Level 4** where you'll work with QEMU's PCI device emulation,
MMIO registers, BAR mapping, and DMA — the real hardware interface.
