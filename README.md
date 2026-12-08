# nRF7120_hub: Thread Border Router and Matter hub on the nRF7120 DK

The nRF7120 Hub is a single-chip Thread Border Router that is also a
Matter-over-Wi-Fi device. It is added to a home with the nRF Matter app's
**+** button, gets its Wi-Fi and Thread network from the phone, and then
manages the Matter devices on its fabric through a web UI at
`http://nRF7120-Hub.local/`.

| Link              | nRF7120 peripheral             |
|-------------------|--------------------------------|
| Thread (802.15.4) | on-chip radio (native, no RCP) |
| Backbone / AIL    | on-chip nRF71 Wi-Fi (station)  |

The Border Router is the Zephyr sample `zephyr/samples/net/openthread/border_router`
(Zephyr OTBR, `CONFIG_OPENTHREAD_ZEPHYR_BORDER_ROUTER`) ported to the nRF7120.
The upstream sample expects an OpenThread RCP host (spinel/HDLC towards a
separate radio). On the nRF7120 both radios are on the same SoC, so OpenThread
runs natively and Wi-Fi is the infrastructure link.

## Features

- **Onboarding over BLE** with the nRF Matter app (Google Play Services flow).
  The hub gets the phone's Wi-Fi through Wi-Fi Network Commissioning on
  endpoint 0. BLE advertising stops after commissioning.
- **HRAP endpoint 1:** device types Network Infrastructure Manager (0x0090)
  and Thread Border Router (0x0091). Clusters: Thread Border Router Management,
  Thread Network Directory and Wi-Fi Network Management.
- **Thread network from the phone:** after commissioning, the app sends the
  phone's preferred Thread dataset (`SetActiveDatasetRequest`, fail-safe
  armed). If the phone has no Thread network, the app creates one and stores
  its credentials on the phone, so Thread devices added later join the hub.
- **Border Router services:** border routing, SRP server and advertising
  proxy, mDNS, Border Agent (vendor "Nordic Semiconductor", model
  "nRF7120 Hub"), NAT64 and TREL start when Wi-Fi is up.
- **Controller of its own fabric:** finds the other nodes (its own SRP table
  first, then operational DNS-SD) and subscribes to them. It sends commands
  with its own operational identity; the app grants it Manage access.
- **Web UI and REST API** at `http://nRF7120-Hub.local/`, published with the
  Border Router's OpenThread mDNS. It shows each node's state, firmware
  version, sensors and events (button presses), and has on/off/level
  controls.

## Repository layout

| Path | Purpose |
|------|---------|
| `hub/` | The nRF7120 Hub application (Border Router + Matter), built with the nRF Connect SDK Matter add-on |
| `hub/src/web/index.html` | Web UI, served from flash |
| `src/`, `prj.conf`, `boards/`, `Kconfig*`, `CMakeLists.txt` | Plain Border Router application (no Matter). `hub/` reuses `src/ot_platform/infra_if.c` from here |
| `src/main.c` | Plain BR: waits for Wi-Fi ready, connects to stored Wi-Fi credentials, resumes a stored Thread network |
| `src/ot_platform/infra_if.c` | Zephyr's `infra_if.c` adapted to the `otPlatInfraIf*(otInstance *, ...)` API of the OpenThread in NCS |
| `overlay-webserver.conf`, `src/web_server/` | Plain BR: the Zephyr sample's optional web UI, unchanged |
| `overlay-debug-routing.conf` | Optional debug logs for OT L2 and IPv6 forwarding |
| `patches/` | Fixes for Zephyr, the Matter SDK and the Matter add-on (see below) |
| `device_qr_codes.pdf`, `tools/mkqr.py` | Setup codes of the hub and the test devices, and the script that generates the sheet |

## SDK

- NCS `main` checked out at sdk-nrf PR
  [#32971](https://github.com/nrfconnect/sdk-nrf/pull/32971)
  (`samples: openthread: Add nRF7120 support to CLI sample`), with
  `west update` run so all modules match the PR manifest.
- Toolchain bundle `b1ec526982` (same as NCS v3.5.0-preview5).
- The Matter SDK (sdk-connectedhomeip) and the Matter add-on (ncs-matter) are
  not in the NCS `main` manifest. They are local clones in
  `C:\ncs\main\modules\lib\matter` and `C:\ncs\main\ncs-matter`, at the
  revisions pinned by ncs-matter's `preview-nrf7120` manifest, and are passed
  to the build as extra Zephyr modules.

### Patches

Apply each patch in the repository it names:

| Patch | Applies to | Fixes |
|-------|------------|-------|
| `zephyr-ipv6-no-host-route-for-onlink-src.patch` | `zephyr` | LAN → Thread replies dropped (issue 7 below) |
| `zephyr-otbr-keep-checksum-for-local-delivery.patch` | `zephyr` | Checksum of packets the BR delivers to itself |
| `zephyr-otbr-vendor-name-txt.patch` | `zephyr` | Vendor name in the `_meshcop._udp` TXT record |
| `connectedhomeip-nrfconnect-chip-build-controller.patch` | Matter SDK | Builds the controller parts the hub needs |
| `connectedhomeip-openthread-dns-subtype-browse.patch` | Matter SDK | DNS-SD subtype browse over OpenThread |
| `connectedhomeip-psa-spake2p-prover.patch` | Matter SDK | PSA SPAKE2+ prover (CRACEN) |
| `ncs-matter-nrf7120-wifi-patch-dtsi-path.patch` | ncs-matter | nRF7120 Wi-Fi patch path in sysbuild |
| `ncs-matter-wifi-with-thread-br.patch` | ncs-matter | Wi-Fi Network Commissioning when Thread is also enabled |
| `ncs-matter-binding-timeout-double-free.patch` | ncs-matter | Heap corruption in devices that use bindings (see below) |

## Build and flash

From Git Bash, with the NCS toolchain environment:

```sh
eval "$(nrfutil sdk-manager toolchain env --as-script sh --ncs-version v3.5.0-preview5)"
export ZEPHYR_BASE=/c/ncs/main/zephyr

cd hub && ./build.sh --sysbuild
nrfutil device program --serial-number <SN> --firmware build/hub/zephyr/zephyr.wifi.hex \
    --options chip_erase_mode=ERASE_ALL,reset=RESET_PIN    # ERASE_ALL = factory new
```

`build.sh` runs `west build` from the `C:\ncs\main` workspace. Another
workspace exists at `C:\ncs\projects`, so west must not be invoked from the
project directory.

If flashing fails with `Access is denied (os error 5)`, use the system
nrfutil instead of the toolchain one: `unset NRFUTIL_HOME` and put the system
nrfutil first in `PATH`.

## Add the hub with the nRF Matter app

The app changes are on branch `hub` of
[uffea/kotlin-nrf-matter](https://github.com/uffea/kotlin-nrf-matter/tree/hub).

1. Put the phone on the Wi-Fi network the hub should use. Use a 5 GHz
   network (see issue 6 below). Turn off any VPN on the phone.
2. Tap **+** and scan the hub's QR code (`device_qr_codes.pdf`, or the
   `SetupQRCode` line in the boot log). Google Play Services commissions the
   hub over BLE onto the phone's Wi-Fi. Accept "Uncertified device: Set up
   anyway" (test DAC).
3. The app adds the hub to its own fabric, marks it as a controller and grants
   it Manage access on every other device of the fabric.
4. Accept "Allow nRF Matter to access your home network?". The app gives the
   hub the phone's preferred Thread network. If the phone has none (no Thread
   Border Router on this Wi-Fi network), the app creates `nRF7120-XXXX` with
   random credentials, gives it to the hub and stores the credentials on the
   phone for the hub's Border Agent ID.
5. Add Thread devices with **+**. They join the hub's Thread network, and the
   hub finds and subscribes to them. Open `http://nRF7120-Hub.local/` to
   control them.

To start over, flash the hub with `ERASE_ALL` and remove it from the app.

### Test devices

The hub was tested with NCS Matter samples on other DKs. They are not part of
this repository; their setup codes are in `device_qr_codes.pdf`.

- **Light bulb:** the add-on's `light_bulb` sample on an nRF54LM20 DK.
- **Light switch:** the add-on's `light_switch` sample on an nRF54L15 DK (a
  sleepy end device), with an extra Generic Switch endpoint so that button
  presses show up as events on the hub. Bind it to the bulb in the app's
  Bindings tab. BUTTON1: short press toggles, long press dims.
- **Weather station:** the `matter_weather_station` sample on a Thingy:53.

## REST API

| Method | Path | |
|---|---|---|
| GET | `/api/status` | hub fabric, Thread role and network |
| GET | `/api/devices` | nodes with state, Basic Information, endpoints |
| GET | `/api/events?since=<seq>` | events: online/offline, button presses, ... |
| POST | `/api/command` | `{"node":3,"endpoint":1,"command":"on\|off\|toggle\|level","value":0-254}` |
| POST | `/api/node` | `{"node":N,"action":"remove"}`: forget an offline node |

## NCS issues found and worked around

1. **Zephyr BR cannot build in NCS as-is.** `nrf/modules/openthread` replaces
   Zephyr's OpenThread module CMake and does not compile the Zephyr BR platform
   glue (`infra_if.c`, `udp.c`, `mdns_socket.c`, `border_agent.c`, `trel.c`,
   `dhcp6_pd.c`, `dns_upstream_resolver.c`) or add its include paths.
   `CONFIG_OPENTHREAD_NET_DIAG_VENDOR_*` values are also not forwarded to
   OpenThread. Fixed in `CMakeLists.txt` and `hub/CMakeLists.txt`.
2. **`otPlatInfraIf*` API mismatch.** The OpenThread in NCS passes
   `otInstance *` to `otPlatInfraIfSendIcmp6Nd`, `otPlatInfraIfHasAddress` and
   `otPlatInfraIfDiscoverNat64Prefix`; Zephyr's `infra_if.c` does not. Fixed by
   `src/ot_platform/infra_if.c`.
3. **Boot-time deadlock with `CONFIG_L2_WIFI_CONNECTIVITY`.**
   `net_l2_wifi_init()` (`nrf/subsys/net/l2_wifi_if_conn/l2_wifi_conn.c`) waits
   `K_FOREVER` on supplicant-ready while holding `conn_mgr_mon_lock`. The ready
   event is delivered by the `net_mgmt` thread, which blocks on that same lock
   when OpenThread raises net_mgmt events during boot. Disabled; the
   application connects instead.
4. **Wi-Fi control heap.** With the BR config the nRF Wi-Fi control pool peaks
   at ~19.9 KB, at the 20 000 B default; the OSAL allocates with `K_FOREVER`,
   so exhaustion hangs Wi-Fi scans. The hub uses 40 000 B.
5. **Wi-Fi power save.** With the default `CONFIG_NRF_WIFI_LOW_POWER=y`,
   LAN → BR pings took 3–6 s (IPv6) or were lost (IPv4), and the driver
   logged `LMAC error: device active for too long` every ~500 ms. Power save
   is disabled.
6. **Wi-Fi on 2.4 GHz without coexistence stalls Thread.** With
   `CONFIG_MPSL_CX` unset (NCS default) and Wi-Fi on 2.4 GHz, the 802.15.4
   driver hung in `RADIO_STATE_CCA_TX` (`ot_radio_workq` blocked on
   `nrf5_data.tx_wait` forever): Thread partitioned, OT buffers filled with the
   TX queue and the BR dropped all mDNS. Enabling `CONFIG_MPSL_CX` +
   `CONFIG_MPSL_CX_NRF71_COEX` fixed the stall, but with coex on, Thread
   traffic was lossy even with Wi-Fi on 5 GHz. Coex is therefore disabled and
   the hub needs a 5 GHz Wi-Fi network.
7. **Zephyr drops LAN → Thread replies.** When forwarding from the backbone,
   `ipv6_route_packet()` adds a /128 host route back to the LAN source with the
   source itself as next hop. Zephyr never runs ND for that next hop, so
   unless the host is already in the neighbor cache, replies fail with
   `Cannot find ... neighbor` / `-ESRCH` and are dropped. The patch skips the
   host route when the source is on-link on the ingress interface.
8. **Neighbor / route tables too small for a real LAN.** Defaults are 8
   entries; the neighbor cache filled up on a home LAN. Raised to 64.
9. **RX data pool too small for a real LAN.** With variable-size net_bufs the
   RX data pool is 4 KiB; mDNS bursts from other devices exhausted it
   (`Data buffer allocation failed`) and NS/ICMP from LAN hosts were dropped.
   Raised to 32 KiB RX / 16 KiB TX, 32 net_pkts each way.

## Pitfalls found

- **Phone VPN:** with a VPN (WireGuard) on the phone, CHIP's UDP replies from
  the hub never reached the app. CASE failed after BLE commissioning (error
  50). Turn the VPN off or exclude the app from it.
- **Hanging app after a failed attempt:** the app's CHIP pairing can hang.
  Force-stop the app and pin-reset the hub.
- **USB power:** the DKs are powered over USB. When an unpowered USB hub
  dropped the boards, the hub stopped advertising and the phone reported
  "Commissionable discovery found no devices". Use a powered USB hub.
- **ZAP device types:** ZAP rejects two device types (NIM + TBR) on one
  endpoint, so the hub sets the Descriptor's device type list at runtime
  (`emberAfSetDeviceTypeList`).
- **Wi-Fi + Thread in the add-on:** with both Wi-Fi and Thread enabled, the
  add-on initialised Thread Network Commissioning. See
  `patches/ncs-matter-wifi-with-thread-br.patch`.
- **Vendor name in `_meshcop._udp`:** Zephyr's border agent wrote the mDNS
  host-name template `<vendor>#0000` into the `vn` TXT entry, so Thread tools
  showed no vendor. `patches/zephyr-otbr-vendor-name-txt.patch` cuts it at `#`;
  the hub advertises vn "Nordic Semiconductor", mn "nRF7120 Hub", instance
  "Nordic Semiconductor nRF7120 Hub #xxxx".
- **Idle CHIP heap:** with `CONFIG_CHIP_MALLOC_SYS_HEAP=y` but `..._OVERRIDE=n`,
  Matter still allocates with libc `malloc` (CHIPMem-Malloc), so the 64 KB sys
  heap stayed empty while the libc arena (the RAM left over, ~12 KB) peaked at
  78 %. The hub disables the CHIP sys heap and cuts the Wi-Fi control heap to
  40 000 B: static RAM 98.4 % → 87.6 %, libc arena ~97 KB.
- **RAM overlap:** the board's application SRAM spans the Wi-Fi IPC shared
  memory at 0x200C0000, and so did the libc malloc arena. The hub overlay ends
  SRAM there and adds `SRAM_HI` above it.
- **`west` workspace:** `C:\ncs\projects\.west` points to a missing manifest,
  so `CONFIG_BUILD_OUTPUT_META=n`.
- **Thread nodes on the hub's own network:** they register with the hub's SRP
  server, and the advertising proxy publishes them on Wi-Fi, but the hub never
  hears its own mDNS answers, so CASE to them timed out. `srp_resolver.cpp`
  answers Matter's `ResolveNodeId()` from the SRP table first.
- **Web server "hang":** with `HTTP_SERVER_MAX_CLIENTS=3`, one browser tab
  polling three APIs in parallel held every client slot, and other clients got
  connect timeouts. Now 5 slots, 5 s inactivity timeout, and sequential fetches
  in the page.
- **NAT64 packet filter assert:** `infra_if_nat64_try_consume_packet()` (also
  upstream) runs under the net_pkt_filter spinlock but blocked on the
  OpenThread mutex. With the mutex contended, this gave
  `ASSERTION FAIL @ spinlock_validate.c:152` in `rx_q[0]` and halted the hub.
  It now uses `openthread_mutex_try_lock()`.
- **Urgent events:** the hub subscribes to events as urgent. Otherwise a Switch
  `LongPress`, which changes no attribute, arrives only with the release.
- **Dimming over a binding:** the app's binding originally covered On/Off only,
  so a dimmer switch's MoveToLevel was never sent. The app now also binds
  Level Control and adds that cluster to the switch's existing ACL entry on
  the target (the bulb allows 4 ACL entries per fabric; a separate entry
  failed with `ResourceExhausted`). The app cannot delete a binding; to
  rebind, factory-reset the switch and add it again.
- **Binding double free:** a sleepy switch (500 ms fast poll) dimming with
  MoveToLevel every 300 ms gets command timeouts. On a timeout the add-on's
  binding handler gave the same `BindingData` to two notifications, and each
  freed it (k_panic in `sys_heap_free`).
  `patches/ncs-matter-binding-timeout-double-free.patch` notifies once.
