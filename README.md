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
| `matter_br/`, `matter_device/` | BR + on-device Matter controller, and its test device config (see "Matter controller on the Border Router") |
| `android/` | nRF Matter Android app with Border Router onboarding (clone + `kotlin-nrf-matter-border-router.patch`, see "Android app onboarding") |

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

## Matter controller on the Border Router (`matter_br/`)

`matter_br/` is a second application: the same Border Router (it reuses
`../src/ot_platform/infra_if.c` and the BR board configuration) plus an
on-device **Matter controller (commissioner)** built with the
[nRF Connect SDK Matter add-on](https://github.com/nrfconnect/ncs-matter).
The plain BR in the top directory is unchanged.

`matter_br` has two Matter roles (Kconfig choice `MATTER_BR_ROLE`):

* **Fabric member** (default, `prj.conf`): the BR is a commissionable Matter
  node that the nRF Matter Android app adds to *its* fabric, and the `mctl`
  commands control the other nodes of that fabric. See
  [Android app onboarding](#android-app-onboarding-br-and-devices-on-one-fabric).
* **Standalone commissioner** (`EXTRA_CONF=overlay-commissioner.conf ./build.sh -p`):
  the BR owns its own fabric and commissions on-network devices itself
  (`mctl pair`). This is the original design described next.

### Design (standalone commissioner)

* **Controller-only Matter node**, set up like chip-tool
  (`examples/chip-tool/commands/common/CHIPCommand.cpp`): no `chip::Server`,
  own fabric (fabric ID `0x7120`, controller node ID `0x1B669`, vendor
  `0xFFF1`) whose root CA is generated by `ExampleOperationalCredentialsIssuer`
  on first boot and persisted in the settings KVS; PSA operational/session
  keystores; group data with the default IPK. The combined
  "server + commissioner" pattern (`CommissionerMain.cpp`) re-initializes the
  global InteractionModelEngine on the controller stack, so it was not used.
* **On-network commissioning only**: the nrfconnect Matter BLE layer is
  peripheral-only, so the controller discovers `_matterc._udp` over DNS-SD
  (OpenThread DNS client -> SRP server of the Thread network) and runs PASE
  over IPv6/Thread. The device must already be attached to the Thread network.
* Matter uses the BR's OpenThread instance (Zephyr L2) and Zephyr sockets;
  `ConnectivityMgr` sets the Thread role to router. The BR starts first
  (Wi-Fi, Thread resume), then the CHIP stack and controller.

### Matter controller files

| File | Purpose |
|------|---------|
| `matter_br/src/border_router.c` | BR start-up from `../src/main.c` (Wi-Fi backbone, Thread resume) |
| `matter_br/src/matter_controller.cpp` | CHIP stack + controller init, pairing, OnOff invoke/read, fabric removal |
| `matter_br/src/controller_shell.cpp` | `mctl` shell commands |
| `matter_br/src/chip_project_config.h` | Session pool, `CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES` (see RAM note) |
| `matter_br/src/mbedtls_strerror_shim.c` | Weak `mbedtls_strerror()` needed by Matter's X.509 code |
| `matter_br/src/default_zap/` | Local data model (root endpoint only), from the add-on template |
| `matter_br/prj.conf`, `boards/` | BR config + Matter controller config (see below) |
| `matter_br/build.sh` | Builds from `C:\ncs\main` with the Matter modules as extra Zephyr modules |
| `matter_device/overlay-thread-preprovision.conf` | Add-on `light_bulb` test device: OT shell, bigger shell buffer/stack |

### SDK setup

NCS `main` has no Matter (it moved to the add-on). The add-on
(`ncs-matter`, revision `a320cfb`, `preview-nrf7120` branch) and
`sdk-connectedhomeip` (`65d3380`, pinned by that add-on revision) were cloned
locally into `C:\ncs\main\ncs-matter` and `C:\ncs\main\modules\lib\matter`
(from the existing `C:\ncs\projects\nRF7120_Matter` workspace, untouched)
and are passed with `-DZEPHYR_EXTRA_MODULES`. Local patches (in `patches/`):

| Patch | Applied to | Why |
|-------|-----------|-----|
| `connectedhomeip-nrfconnect-chip-build-controller.patch` | Matter SDK | nrfconnect CMake had no way to pass `chip_build_controller`; now follows `CONFIG_CHIP_CONTROLLER` |
| `connectedhomeip-openthread-dns-subtype-browse.patch` | Matter SDK | OpenThread DNS-SD browse of a subtype (`_S15._sub._matterc._udp`) parsed the type as `_S15`/`_sub`; the follow-up resolve then had no host/port and discovery silently failed |
| `connectedhomeip-psa-spake2p-prover.patch` | Matter SDK | PSA SPAKE2+ **prover** (only used by commissioners): (1) CRACEN imports only the PSA-format reduced w0‖w1 (64 B) — reduce w0s/w1s mod n when the 80 B import is not supported; (2) the PSA 1.2 sequence needs confirmV input before confirmP output — defer cA to `KeyConfirm()` |
| `ncs-matter-nrf7120-wifi-patch-dtsi-path.patch` | add-on | sysbuild added a Wi-Fi patch dtsi path that no longer exists in NCS main |
| `zephyr-otbr-keep-checksum-for-local-delivery.patch` | Zephyr | with nRF71 TX checksum offload, the OTBR zeroed checksums of *all* packets injected from Thread, so UDP/ICMPv6 replies **to the BR itself** were dropped (only forwarded traffic worked) |

Controller-specific Kconfig (Matter defaults are for end devices):
`CONFIG_CHIP_CONTROLLER`, `CONFIG_CHIP_ENABLE_READ_CLIENT`,
`CONFIG_CHIP_FACTORY_DATA_NONE`, `CONFIG_BT=n`, own 64 KB Matter heap without
the global `malloc` override, `CONFIG_CHIP_TASK_STACK_SIZE=16384` (8 KB
overflows in attestation), PBKDF2-HMAC and SPAKE2+ key types for the PASE
prover, `CONFIG_CHIP_CRYPTO_USE_X509=y` (needed to validate the DAC/PAI chain),
`OPENTHREAD_MAX_STATECHANGE_HANDLERS=5`, `CONFIG_CHIP_BOOTLOADER_NONE`.

**nRF7120 RAM trap:** the board devicetree reserves the Wi-Fi IPC shared memory
at `0x200C0000` (20 KB) but leaves it inside the linker's SRAM region. An image
using more than ~768 KB RAM silently gets its data/stacks overwritten by the
Wi-Fi core (first seen as an `openthread` thread crash with the ICMsg magic in
its stack). The default `DeviceCommissioner` pool (64 devices, 169 KB) did
exactly that; with `CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES=4` the image ends
at `0x200B47BC`. Check `_end` (`arm-zephyr-eabi-nm zephyr.elf | grep " _end$"`)
after configuration changes.

Memory: FLASH 1.67 MB (40 %), RAM 739 KB (71 %) vs. 1.20 MB / 576 KB for the plain BR.

### Build, flash, use

```sh
cd matter_br && ./build.sh            # needs the toolchain env (tcenv) as for the BR
nrfutil device program --serial-number <SN> --firmware build/matter_br/zephyr/zephyr.wifi.hex \
    --options chip_erase_mode=ERASE_RANGES_TOUCHED_BY_FIRMWARE,verify=VERIFY_READ
```

The add-on MRAM layout moves the settings partition, so provision again after
the first flash (`wifi cred add ...`, `ot dataset set active <tlvs>`,
`ot ifconfig up`, `ot thread start`); afterwards the BR restarts by itself.

Test device: add-on `light_bulb` on the nRF54L15 DK, built in the
`nRF7120_Matter` workspace with `matter_device/overlay-thread-preprovision.conf`
and joined to the Thread network from its shell
(`ot dataset set active <tlvs>`, `ot ifconfig up`, `ot thread start`).
Its commissioning window closes after a while; reset it before pairing.

```text
mctl info
mctl pair 0x10 34970112332     # node ID, manual pairing code (or MT:... QR payload)
mctl toggle 0x10 [endpoint]    # also: on, off
mctl read 0x10 [endpoint]      # OnOff attribute
mctl unpair 0x10               # RemoveFabric on the device
```

### Verified 2026-12-01 (MyHome19, nRF54L15 `light_bulb` as node 0x10)

| Check | Result |
|-------|--------|
| Discovery | `_matterc._udp` found via the network SRP server, address via AAAA query |
| PASE | established (CRACEN SPAKE2+ prover) |
| Attestation | DAC/PAI verified against the Matter test PAA |
| Commissioning | all stages to `CommissioningComplete` in ~6.5 s |
| Control | read off -> toggle -> read on -> off -> read off |
| After BR reset | CASE re-established, toggle/read OK (fabric and keys persisted) |

Known open points: the Zephyr BR glue `handle_ra_from_ot()` mirrors RIOs as
Thread-interface routes with a garbage next hop and uses RIO/PIO lifetimes
without `ntohl` (harmless here, not fixed); one spinlock assertion in `rx_q[0]`
was seen once during `net ping` before the checksum fix and not reproduced;
the commissioner does not persist a list of paired nodes; the device attestation
trust store is the Matter test PAA store (production devices need the DCL PAAs).

## Android app onboarding: BR and devices on one fabric

The [nRF Matter app](https://github.com/nordicsemi/kotlin-nrf-matter) (cloned
into `android/kotlin-nrf-matter`, base `0f3f262`; changes in
`android/kotlin-nrf-matter-border-router.patch`) owns the fabric. The BR and
the devices are commissioned into it, so one set of node IDs is valid both in
the app and on the BR's `mctl` shell.

```text
            nRF Matter app (fabric owner, root CA, node IDs)
             |  on-network (Wi-Fi/mDNS)       |  BLE + Thread dataset of the BR
             v                                v
   nRF7120 BR (node 2) --- CASE over Thread ---> light bulb (node 3, MyHome19)
   mctl on/off/toggle/read 3        ACL on the bulb: app = Administer, BR = Operate
```

### Border Router side (`matter_br`, fabric member role)

* Regular Matter server from the add-on (`Nrf::Matter::PrepareServer()` /
  `StartServer()`), no BLE: commissioned **on-network** over DNS-SD. The
  commissionable service is registered with the Thread SRP server and
  advertised on the LAN by the advertising proxies. The window opens at boot
  while the BR has no fabric, and with `mctl window`.
* `mctl on|off|toggle|read <node> [ep]` use `Server::GetCASESessionManager()`
  with the BR's operational credentials on the fabric (`mctl fabric <idx>`
  selects one if the BR is on several fabrics; default: the first).
* Data model `src/default_zap/br_node.zap` = CHIP `thread-br-app`: root node +
  endpoint 1 **Thread Border Router** (0x0091) with Thread Network Diagnostics
  and **Thread Border Router Management** (0x0452). The delegate is CHIP's
  `GenericOpenThreadBorderRouterDelegate` (not built by the nrfconnect
  platform, so compiled into the app, `src/thread_br_management.cpp`). The app
  reads the active dataset with `GetActiveDatasetRequest`.
* `CONFIG_CHIP_LAST_FABRIC_REMOVED_NONE=y`: removing the BR from its last fabric
  never factory-resets it (that would erase the Wi-Fi credentials and the
  Thread dataset). `mctl leave <idx>` removes a fabric locally (and reopens the
  window when none is left).
* Own discriminator `0x712` (manual code `14970112338`, QR
  `MT:Y.K90Q1212W30648G00`), so the BR differs from Matter samples that use the
  test default 3840. The manual code only carries the top 4 bits, so `0xF72`
  would still have given the same code as the samples.
* Test DAC (`CONFIG_CHIP_FACTORY_DATA_NONE`), VID `0xFFF1`, PID `0x8000`.
* Memory: FLASH 1.55 MB (37 %), RAM 720 KB (69 %), `_end` `0x200AFAFC`.

```text
mctl info              # fabrics (index, fabric ID, node ID), window state, setup codes
mctl window            # open the on-network commissioning window (15 min)
mctl fabric <idx>      # fabric used by on/off/toggle/read
mctl leave <idx>       # remove a fabric from the BR (other settings are kept)
mctl toggle 3          # also: on, off, read <node> [endpoint]
```

### App side (Android)

New **Border Router** tab:

1. **Add Border Router**: setup code of the BR -> `pairDeviceWithCode(...,
   useOnlyOnNetworkDiscovery = true)`, no network credentials. The device is
   stored with `isController = true`.
2. The app writes an **ACL entry** (CASE, privilege **Operate**, all clusters)
   for the BR's node ID on every device of the fabric. It also does this
   automatically for each device commissioned later (both flows), and
   "Grant access to all devices" retries it. Decommissioning the BR removes
   its entries again.
3. **Add Thread device to the Border Router's network**: the app reads the
   dataset from the BR (Thread BR Management cluster), then commissions the
   device **over BLE with its own CHIP controller**
   (`AndroidBleManager(context)` scans by discriminator) and provisions that
   dataset.

Why the extra BLE flow: the app's normal "+" flow goes through Google Play
Services, which always provisions **its own preferred Thread credentials**.
In this home that is the Google Nest network `NEST-PAN-C658`, not MyHome19. A
device added with "+" is still on the app's fabric and controllable from the
app, but the BR cannot reach it (`mctl read` -> operational discovery timeout
0x32, the node is on another Thread network). Devices added from the Border
Router tab join the BR's own network and work from both sides.
The tab's "Show phone's preferred Thread network" button reads it with the
Thread Network API (`getPreferredCredentials`, consent dialog). On
2026-12-02 it was still `NEST-PAN-C658` (ext PAN ID `7f1c0f020439dc85`).

Library changes (`lib/`): `AccessController` (ACL grant/revoke),
`DirectCommissioner` (on-network and BLE+Thread commissioning without Google
Play Services), `ThreadDatasetReader`, `Fabric.commissionController()`,
`syncControllerAccess()`, `commissionToBorderRouterNetwork()`, and
`Device.isController`. iOS has stubs only (throws `UnsupportedOperationException`).

Build: `./gradlew :androidApp:assembleDebug` with
`JAVA_HOME="C:\Program Files\Android\Android Studio\jbr"` and
`local.properties` -> `sdk.dir`; install with `adb install -r
androidApp/build/outputs/apk/debug/androidApp-debug.apk`.

### Verified 2026-12-02 (Pixel 6a, Android 17; nRF7120 BR; nRF54L15 `light_bulb`)

| Check | Result |
|-------|--------|
| BLE device via "+" (Google Play Services) | node 1 on the app fabric, app on/off OK, but on `NEST-PAN-C658`, so the BR cannot reach it |
| Add BR on-network | node 2, CASE from the app, ACL Operate granted on node 1 |
| Decommission node 1 from the app | both fabrics removed, bulb back in BLE commissioning mode |
| BLE device via Border Router tab | node 3 on **MyHome19** (BR dataset), ACL for the BR granted automatically |
| BR CLI -> node 3 | `read` off, `toggle`, `read` on |
| App <-> BR | app shows the state set by the BR; app off -> `mctl read 3` = off |
| BR reboot (pin reset) | fabric persisted, `toggle`/`read` on node 3 OK |

Not done / open: the commissioner role (`overlay-commissioner.conf`) was not
rebuilt after the Kconfig split. The iOS app has no Border Router support.
Production use needs real DAC/factory data on the BR and a vendor ID instead
of the test VIDs (`0xFFF1` device, `0xFFF4` app).
