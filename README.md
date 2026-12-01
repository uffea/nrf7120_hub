# OpenThread Border Router on nRF7120 DK

Port of the Zephyr sample `zephyr/samples/net/openthread/border_router`
(Zephyr OTBR, `CONFIG_OPENTHREAD_ZEPHYR_BORDER_ROUTER`) to the nRF7120 DK as a
**single-chip** Thread Border Router:

| Link                      | nRF7120 peripheral               |
|---------------------------|----------------------------------|
| Thread (802.15.4)         | on-chip radio (native, no RCP)   |
| Backbone / AIL            | on-chip nRF71 Wi-Fi (station)    |

The upstream sample expects an OpenThread RCP host (spinel/HDLC towards a
separate radio). On the nRF7120 both radios are on the same SoC, so the
OpenThread stack runs natively and Wi-Fi is the infrastructure link.

## SDK

* NCS `main` checked out at sdk-nrf PR
  [#32971](https://github.com/nrfconnect/sdk-nrf/pull/32971)
  (`samples: openthread: Add nRF7120 support to CLI sample`), with
  `west update` run so all modules match the PR manifest.
* Toolchain bundle `b1ec526982` (same as NCS v3.5.0-preview5).

## Files

| File | Purpose |
|------|---------|
| `prj.conf`, `Kconfig`, `src/web_server/`, `overlay-webserver.conf` | Unchanged from the Zephyr sample |
| `CMakeLists.txt` | Zephyr sample + adds the Zephyr BR platform glue that NCS's OpenThread module CMake omits |
| `src/ot_platform/infra_if.c` | Zephyr's `infra_if.c` adapted to the `otPlatInfraIf*(otInstance *, ...)` API of the OpenThread in NCS |
| `src/main.c` | Waits for Wi-Fi ready, connects to stored Wi-Fi credentials, resumes a stored Thread network |
| `boards/nrf7120dk_nrf7120_cpuapp.conf` | Native OT radio, nRF71 Wi-Fi station, flash-backed settings, stack sizes from PR #32971 |
| `boards/nrf7120dk_nrf7120_cpuapp.overlay` | Wi-Fi ROM patch, PSA RNG entropy, enables `wifi` and `ieee802154` |
| `Kconfig.sysbuild` | Wi-Fi sysbuild defaults from the NCS Wi-Fi samples |
| `patches/zephyr-ipv6-no-host-route-for-onlink-src.patch` | Zephyr fix (applied to `C:\ncs\main\zephyr`), see issue 7 |
| `overlay-debug-routing.conf` | Optional: debug logs for OT L2 and IPv6 forwarding (`-DEXTRA_CONF_FILE=overlay-debug-routing.conf`) |

## Build and flash

Run from inside the `C:\ncs\main` west workspace (another workspace exists at
`C:\ncs\projects`, so west must not be invoked from the project directory):

```sh
# toolchain environment (Git Bash)
eval "$(nrfutil sdk-manager toolchain env --as-script sh --ncs-version v3.5.0-preview5)"
export ZEPHYR_BASE=/c/ncs/main/zephyr

cd /c/ncs/main
west build -p -b nrf7120dk/nrf7120/cpuapp --sysbuild \
    -d C:/ncs/projects/nRF8120_otbr/build C:/ncs/projects/nRF8120_otbr
west flash -d C:/ncs/projects/nRF8120_otbr/build --erase
```

If `west flash` fails with `Access is denied (os error 5)`, use the system
nrfutil instead of the toolchain one: `unset NRFUTIL_HOME` and put the system
nrfutil first in `PATH`.

Optional web UI / REST API: add `-DEXTRA_CONF_FILE=overlay-webserver.conf`.

## Running

Shell is on the DK's VCOM (115200 8N1).

1. Connect the Wi-Fi backbone (credentials are saved; `main()` reconnects to
   them on every boot once the supplicant is ready):

   ```
   wifi cred add -s <SSID> -k 1 -p <password>
   wifi cred auto_connect
   ```

   When the Wi-Fi interface comes up the BR services (border routing, SRP,
   mDNS, border agent, NAT64, TREL ...) start automatically.

2. Form a Thread network (stored in flash, resumed on next boot):

   ```
   ot dataset init new
   ot dataset commit active
   ot ifconfig up
   ot thread start
   ot state            # -> leader
   ```

3. Verify:

   ```
   ot br state         # -> running
   ot br omrprefix
   ot netdata show
   net iface
   ```

Thread devices (e.g. an nRF54L15 DK running the NCS OT CLI sample) can join
with `ot dataset set active <tlvs>` using the output of `ot dataset active -x`.

## NCS issues found and worked around

All workarounds live in this project except issue 7, which needs a
small Zephyr change (`patches/`, applied to `C:\ncs\main\zephyr`; revert
with `git checkout subsys/net/ip/ipv6.c`).

1. **Zephyr BR cannot build in NCS as-is.** `nrf/modules/openthread` replaces
   Zephyr's OpenThread module CMake and does not compile the Zephyr BR platform
   glue (`infra_if.c`, `udp.c`, `mdns_socket.c`, `border_agent.c`, `trel.c`,
   `dhcp6_pd.c`, `dns_upstream_resolver.c`) or add its include paths.
   `CONFIG_OPENTHREAD_NET_DIAG_VENDOR_*` values are also not forwarded to
   OpenThread. Fixed in `CMakeLists.txt`.
2. **`otPlatInfraIf*` API mismatch.** The OpenThread in NCS passes
   `otInstance *` to `otPlatInfraIfSendIcmp6Nd`, `otPlatInfraIfHasAddress` and
   `otPlatInfraIfDiscoverNat64Prefix`; Zephyr's `infra_if.c` does not. Fixed by
   `src/ot_platform/infra_if.c`.
3. **Boot-time deadlock with `CONFIG_L2_WIFI_CONNECTIVITY`.**
   `net_l2_wifi_init()` (`nrf/subsys/net/l2_wifi_if_conn/l2_wifi_conn.c`) waits
   `K_FOREVER` on supplicant-ready while holding `conn_mgr_mon_lock`. The ready
   event is delivered by the `net_mgmt` thread, which blocks on that same lock
   when OpenThread raises net_mgmt events during boot. The first Wi-Fi shell
   command then hangs. Disabled; `main.c` connects instead.
4. **Wi-Fi control heap too small.** With the BR config the nRF Wi-Fi control
   pool peaks at ~19.9 KB, at the 20 000 B default; the OSAL allocates with
   `K_FOREVER`, so exhaustion hangs `wifi scan`. Set to 60 000 B.
5. **Wi-Fi power save.** With the default `CONFIG_NRF_WIFI_LOW_POWER=y`,
   LAN -> BR pings took 3-6 s (IPv6) or were lost (IPv4), and the driver
   logged `LMAC error: device active for too long` every ~500 ms. Power save
   is not a goal for this project, so it is disabled (`n`); both effects are
   gone.
6. **Wi-Fi on 2.4 GHz without coexistence stalls Thread.** With
   `CONFIG_MPSL_CX` unset (NCS default) and Wi-Fi on 2.4 GHz, the 802.15.4
   driver hung in `RADIO_STATE_CCA_TX` (`ot_radio_workq` blocked on
   `nrf5_data.tx_wait` forever): Thread partitioned, OT buffers filled with the
   TX queue (14/96 free) and the BR dropped all mDNS (below
   `OPENTHREAD_ZEPHYR_BORDER_ROUTER_MDNS_BUFFER_THRESHOLD`). Enabling
   `CONFIG_MPSL_CX` + `CONFIG_MPSL_CX_NRF71_COEX` (and the SR power-up notify in
   `main.c`) fixed the stall, but with coex on, Thread traffic was lossy even
   with Wi-Fi on 5 GHz. Coex is therefore left disabled and a 5 GHz backbone is
   used; re-enable both options for a 2.4 GHz backbone.
7. **Zephyr drops LAN -> Thread replies (Zephyr bug).** When forwarding from
   the backbone, `ipv6_route_packet()` adds a /128 host route back to the LAN
   source with the source itself as next hop (infinite lifetime). Zephyr never
   runs ND for that next hop, so unless the host already is in the neighbor
   cache, replies fail with `Cannot find ... neighbor` / `-ESRCH` and are
   dropped. Worked on the quiet Pi network by chance. Fix: skip the host route
   when the source is on-link on the ingress interface (normal on-link path
   then resolves it).
8. **Neighbor / route tables too small for a real LAN.** Defaults are 8
   entries; the neighbor cache was full on the home LAN. Raised to 64.
9. **RX data pool too small for a real LAN.** With variable-size net_bufs the
   RX data pool is 4 KiB; mDNS bursts from other devices exhausted it
   (`Data buffer allocation failed`) and NS/ICMP from LAN hosts were dropped.
   Raised to 32 KiB RX / 16 KiB TX, 32 net_pkts each way.

## Linux hosts on the backbone

Linux only installs the BR's route to the Thread OMR prefix (an RA Route
Information Option) when `accept_ra_rt_info_max_plen >= 64`:

```sh
sudo sysctl -w net.ipv6.conf.<iface>.accept_ra_rt_info_max_plen=64
```

## Verified on nRF7120 DK (PCA10217, nRF7120 ENGA), 2026-11-30

Setup: RPi5-TestAP (hostapd on a Raspberry Pi, 5 GHz ch 149, WPA2) as the
backbone; nRF54L15 DK running `nrf/samples/openthread/cli` as a Thread child.

| Check | Result |
|-------|--------|
| Wi-Fi association + DHCPv4 | 192.168.99.146 |
| `ot br state` / `ot srp server state` / `ot ba state` | running / running / Active |
| RA on backbone | Pi autoconfigures from on-link prefix, installs OMR route via BR |
| mDNS `_meshcop._udp`, `_trel._udp` | advertised (`nRF7120-BorderRouter #F89A`) |
| Thread child -> Pi (IPv6) | 10/10, avg 14.6 ms |
| Pi -> Thread child (IPv6) | 20/20, avg 17.5 ms; 500 B: 5/5, avg 86 ms |
| Thread child -> Pi IPv4 via NAT64 | 5/5, avg 14.2 ms |
| SRP register from child -> mDNS on LAN | service + host AAAA resolved from the Pi |
| Thread dataset persists across reset | yes |
| `wifi scan` with Thread running | yes |
| Cold boot, no manual commands | Wi-Fi auto-connects (~15 s), Thread resumes as leader, BR running |
| Pi -> BR Wi-Fi (IPv4) | 5/5, avg 1.1 ms |

## Verified on home LAN (TockarpTest, 5 GHz ch 36, WPA2), 2026-12-01

Same nRF54L15 Thread child. LAN hosts: a Raspberry Pi on Ethernet (Linux) and
this Windows PC. Other Thread BRs present on the LAN (Home Assistant, Google
Nest Hub Max, Apple). Coex off, issues 7-9 fixed, clean boot, no manual steps.

| Check | Result |
|-------|--------|
| Wi-Fi auto-connect + DHCPv4 | 192.168.1.91 |
| `ot br state` | running; favors the LAN router's on-link prefix `fda4:...::/64` |
| mDNS `_meshcop._udp` from the PC | `nRF7120-BorderRouter #F89A` (alongside the other BRs) |
| Pi -> Thread child (IPv6) | 30/30, avg 18.0 ms |
| Thread child -> Pi (IPv6) | 30/30, avg 15.6 ms |
| Thread child -> Pi / LAN router IPv4 via NAT64 | 10/10, 10/10 |
| PC -> Thread child | 15/15, 500 B 10/10, 1200 B 5/5; see note |
| SRP register from child -> mDNS on LAN | service + host AAAA resolved from the Pi |

PC note: the Windows PC intermittently reports `PING: transmit failed. General
failure` in streaks (the packet is never sent by Windows), while the Pi on the
same LAN and the PC's own pings to the BR link-local are loss-free at the same
time. Windows Defender ATP / Network Inspection runs on this PC; not
investigated further.

Note: the NCS OT CLI sample on the nRF54L15 keeps its dataset but does not
auto-start; after a reset run `ot ifconfig up` and `ot thread start` (and
re-add SRP client settings, which are not persisted).

## Joined the existing home Thread network (MyHome19), 2026-12-01

The BR was moved onto the household Thread/Matter network (also served by
Home Assistant OTBR and another BR) with
`ot thread stop; ot ifconfig down; ot dataset set active <tlvs>; ot ifconfig up; ot thread start`
(channel 25, PAN 0xde18, ext PAN a44a3f55100c4b74, mesh-local fda4:4a3f:5510::/64).
The nRF54L15 test node was moved too.

| Check | Result |
|-------|--------|
| Attach | child, then router, in the existing partition; 2 BR peers seen |
| OMR prefix | defers to the network's `fd12:a6d6:9f35::/64` (own prefix not published) |
| Network data contributed | only `fc00::/7 sa med` route |
| SRP server / NAT64 | own SRP server `stopped`, network's existing one stays in use; NAT64 via the existing `fd12:a6d6:9f35:ffff::/96` |
| LAN routes | Pi learns the nRF7120 as one of 3 ECMP next hops for `fd12:a6d6:9f35::/64` |
| Pi -> nRF54L15 pinned via the nRF7120 | 30/30, avg 22.9 ms; 500 B 5/5 (BR thread0 TX +35) |
| nRF54L15 -> Pi IPv6 | 20/20, avg 20 ms |
| nRF54L15 -> Pi / router IPv4 (NAT64) | 10/10, 10/10 |
| `_meshcop._udp` | `nRF7120-BorderRouter #F89A`, `nn=MyHome19`, `mn=nRF7120DK` |
| OT buffers / TX queue | 95/96 free, empty |
