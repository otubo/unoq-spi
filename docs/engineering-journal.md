# Engineering journal: Building an LTE router with Arduino UNO Q

## Motivation

Build a portable LTE/eSIM router for an iPad using USB-C,
while preserving the USB device connection and exposing
STM32 peripherals to the Qualcomm Linux subsystem.

## SPI transport

- Replace the initial polling transport with DMA.
- Introduce zero-copy buffer swapping.
- Preserve the original instruction and data cache configuration.
- Introduce protocol v2 with fixed-size 1536-byte frames.
- Optimize CRC32 using a software lookup table.
- Evaluate STM32 hardware CRC and GPDMA acceleration.
- Reach 17.436 Mbps payload throughput without an artificial gap.
- Introduce hardware RDY synchronization using PG13/GPIO70.
- Recover abandoned sessions without resetting the MCU.
- Reproduce incomplete SPI transfer failures.
- Diagnose a frame-boundary DMA completion race using OpenOCD.
- Require completion of both RX and TX DMA channels.
- Implement a progress watchdog and abort recovery.
- Validate 141 consecutive incomplete transactions.
- Harden CRC DMA error handling and completion timeouts.
- Inject simulated reload failures and lost completion notifications.

## v0.13.0

Commit: 8deaeea

Final validation:
- 1,110,000 valid payload frames.
- 1.665 GB of verified payload.
- 101 deliberately corrupted frames rejected.
- 201 injected scheduling stalls tolerated.
- 12.444 Mbps under combined fault injection.

## USB Internet gateway

- Reuse the existing composite USB gadget and ECM interface.
- Enable IPv4 forwarding and nftables masquerading.
- Discover that DHCP explicitly suppressed router and DNS options.
- Correct DHCP configuration.
- Diagnose a stale ECM connection using tcpdump and ARP.
- Trigger USB re-enumeration without disconnecting power.
- Observe a rebind EBUSY error despite successful DHCP renewal.
- Achieve approximately 248 Mbps download and 235 Mbps upload
  on the iPad with Wi-Fi as the Arduino's upstream.
- Confirm 553.08 MB forwarded using nftables counters.
- Persist router configuration through systemd and sysctl.

## UART and PPP

- Discover USART1 is reserved for the Zephyr console.
- Enable asynchronous UART and allocate GPDMA channels 5 and 6.
- Disable UART console logging in the experimental core.
- Discover CONFIG_PPP is disabled in the shipping Linux kernel.
- Locate matching kernel headers and Module.symvers.
- Retrieve the exact kernel source commit using sparse checkout
  after encountering HTTP 429 on GitHub Raw.
- Build slhc, ppp_generic and ppp_async as external modules.
- Verify matching kernel vermagic.

Kernel source commit:
122c2c22d838ca826e7f4e7360df96fb4e8f7ad2

## Remaining limitations

- LTE modem hardware and eSIM provisioning are not yet integrated.
- UART DMA has been built but not functionally validated.
- PPP modules have been built but require runtime validation.
- Independent processor reboot safety requires validation.
- USB router persistence requires cold-boot validation.
- Simulated CRC faults do not establish physical DMA fault tolerance.

## Physical UART DMA validation

- Connect Arduino D1 (TX) directly to D0 (RX).
- Compile asynchronous UART loopback firmware.
- Initially observe SPI frames filled entirely with 0xff.
- Inspect Cortex-M33 registers through OpenOCD.
- Find no active processor fault.
- Resolve the PC to the Zephyr PendSV context switch handler.
- Discover missing explicit initialization of deferred SPI3.
- Correct the sketch and successfully repeat the experiment.
- Verify 128 bytes transmitted and received with zero errors
  and byte-for-byte payload integrity.
- Confirm simultaneous availability of SPI and UART DMA.

## Linux virtual serial device

- Extract a reusable SPI UART transport library.
- Implement unoq-modemd using a Linux pseudo-terminal.
- Expose the STM32 USART as /dev/unoq-modem.
- Validate 8192 pseudorandom binary bytes end-to-end.
- Verify zero data corruption or duplication.
- Achieve 74040 bit/s application payload throughput.
- Complete 116 SPI transactions in the test.

## PPP over physical SPI UART transport

- Establish two independent Linux network namespaces.
- Negotiate PPP LCP and IPCP using the external kernel modules.
- Transport real PPP traffic through the Qualcomm SPI controller,
  STM32 SPI DMA, USART1 DMA and physical TX/RX loopback.
- Verify 10 ICMP packets with zero packet loss.
- Verify 6106 serial bytes through 748 SPI transactions.
- Observe mean round-trip latency of approximately 306.7 ms.
- Confirm PPP filtering is unavailable but basic PPP works.
- Complete the experiment without replacing the Linux kernel.

## Virtual LTE modem

- Implement AT command and PPP data modes.
- Simulate SIM readiness, signal strength, network registration
  and packet service attachment.
- Use standard Linux chat and pppd utilities.
- Validate APN configuration and ATD*99# dialing.
- Transition from AT commands to binary PPP traffic.
- Negotiate dynamic IPv4 assignment through IPCP.
- Verify six ICMP packets with zero packet loss.
- Verify 4005 serial bytes across 714 SPI transactions.
- Achieve approximately 307.8 ms mean round-trip latency.
- Complete the full simulated modem connection lifecycle
  over the physical SPI UART transport.

## v0.19.0 - Virtual LTE gateway over USB Ethernet

Date: 2026-12-08

Implemented an end-to-end IPv4 gateway connecting an iPad
through USB ECM, Linux bridging, isolated network namespaces,
PPP, SPI DMA and STM32 USART DMA.

The virtual LTE operator uses the host Wi-Fi as its upstream
Internet connection. No physical cellular modem is involved.

Engineering findings:

- Policy routing is unavailable in the running Qualcomm kernel.
- Moving the USB ECM interface into another namespace resulted
  in stalled Ethernet communication despite active carrier.
- UDC soft_connect restored USB communication without rebooting.
- A Linux bridge and veth pair avoided moving the physical
  USB interface across namespaces.
- DHCP, ARP, public DNS and TCP/IP connectivity were verified.
- A local HTTP server behind the virtual modem returned three
  successful HTTP responses to the iPad.
- NeverSSL exhibited timeouts even over the direct Wi-Fi path.
- Example.com returned HTTP 200 over PPP in 785.563 ms.
- Public HTTPS loaded successfully in Safari with competing
  traffic temporarily isolated.
- PPP queue congestion remains a limitation under normal load.

Final session statistics:

- PPP connection duration: 19.2 minutes.
- SPI transactions: 86316.
- Verified hardware relay bytes: 1613919.
- Initial sequence: 20259.
- Next sequence: 63417.
- Original USB and Wi-Fi network configuration restored.

Next steps: higher UART baud rate, RDY-driven SPI scheduling,
session synchronization and congestion management.

## v0.20.0 - High-speed UART and end-to-end LTE emulation

- Increased UART speed to 921600 baud.
- Enabled RDY-driven SPI transfers at 24 MHz.
- Reproduced single-byte RX loss using both accelerated and legacy SPI.
- Identified DMA buffer replacement as the likely failure window.
- Enabled USART1 hardware FIFO.
- Variable payload regression: 1024 blocks, 84133 bytes, zero mismatches.
- Validated unrestricted HTTPS browsing from an iPad over USB Ethernet.
- PPP session duration: 2.8 minutes.
- UART TX, UART RX and verified relay bytes: 2421700 each.
- SPI transactions: 155924.
- Internal PPP RTT: 16.957 ms.
- Public ICMP RTT: 27.924 ms.
- RDY startup and shutdown passed.
- Original USB networking restored successfully.
- Fixed Arduino loader const qualifier and USB Kconfig warnings.
- Archived historical builds after exhausting the home partition.

The cumulative Arduino core patch supersedes the earlier UART DMA
variant patch. Circular DMA, queue management, idle polling and
automatic session synchronization remain future improvements.

## v0.21.0 - Linux transport performance tuning

- Implemented adaptive PTY polling with a 1-5 ms idle backoff.
- Reduced observed idle daemon CPU usage from 18.5% to approximately 6.2%.
- Replaced host bitwise CRC32 with a 256-entry lookup table.
- Implemented payload-dependent UART TX pacing with a 200 us guard.
- Increased PPP hardware relay batching from 256 to 1024 bytes.
- Strict variable-size UART regression: 84133 bytes, exact TX/RX.
- Batched UART regression: 167644 bytes, 284908 bit/s, exact TX/RX.
- TCP benchmark: 24529 to 33591 bytes/s, approximately 36.9% improvement.
- TCP payload integrity verified using SHA256 and byte comparison.
- PFIFO 64: 34658 bytes/s, idle RTT 14.282 ms, loaded RTT 574.072 ms.
- PFIFO 8: 34687 bytes/s, idle RTT 14.833 ms, loaded RTT 592.303 ms.
- Reducing the queue limit did not resolve loaded latency.
- No packet loss or qdisc drops during the controlled latency tests.
- Final gateway UART TX/RX/relay bytes: 1776429 each.
- Final gateway SPI transactions: 127878.
- RDY shutdown and original network restoration completed.
- No STM32 firmware changes.

One adaptive polling regression reported 256 unexpected RX bytes.
Subsequent strict regressions did not reproduce the anomaly.
The root cause remains unconfirmed.

### Deferred work

- Build external Linux traffic-control modules against kernel
  7.0.0-g122c2c22d838, reusing the PPP module build infrastructure.
- Evaluate sch_fq_codel, sch_codel, sch_fq and sch_cake.
- Investigate buffering across PTY, PPP and hardware relay layers.
- Evaluate fair queueing and active queue management under load.
- Implement automatic session synchronization and exclusive ownership.
- Eliminate redundant SPI pipeline transactions where safe.
- Integrate and validate a physical LTE modem.

## v0.22.0 - Automatic session recovery and graceful shutdown

Date: 2026-12-08

### Implementation

- Added nonce-protected, read-only UART session discovery.
- Automatic sequence synchronization replaces manual sequence tracking.
- Firmware reports pending RX data, UART busy state, faults and drops.
- Dirty sessions are rejected rather than silently discarding data.
- Added exclusive SPI ownership and stale PTY symlink recovery.
- Added RDY recovery following an unexpected daemon termination.
- Implemented ordered PPP, relay and UART shutdown.
- Added independent accounting for UART TX, RX and PTY delivery.
- Added gateway locking, explicit preflight diagnostics and network
  restoration checks.

### Validation

- Firmware build: 72,628 bytes flash, 38,664 bytes RAM.
- Three consecutive automatic session restarts passed.
- Concurrent daemon ownership rejection passed.
- Idle daemon SIGKILL recovery passed without resetting the STM32.
- Strict variable-size UART test: 1,024 blocks, 84,133 verified bytes.
- Final strict regression throughput: 70,844 bit/s.
- First successful iPad Speedtest over the virtual LTE transport:
  0.22 Mbit/s download, 0.16 Mbit/s upload, 47 ms ping.
- The Internet uplink remains Wi-Fi; the LTE modem is emulated.

### Failures and lessons learned

The initial gateway shutdown interrupted concurrent transport operations.
UART TX exceeded RX by 256 bytes. Automatic restart correctly rejected
the dirty firmware session. Manual recovery drained 410 bytes; the
difference was not fully reconciled.

A subsequent gateway failure left network namespaces, a bridge, NAT
rules and an orphaned dnsmasq process. Controlled recovery restored
the original network. Gateway lifecycle management was hardened.

A later SPI ioctl returned ETIMEDOUT during USB logical reenumeration,
at the same time as a FunctionFS kernel warning. The next automatic
session discovery recovered sequence 120644 instead of 120643,
demonstrating that the MCU had advanced despite the host-side error.

Disabling SPI runtime power management allowed the subsequent gateway
test to complete successfully. This is an experimental workaround,
not a confirmed root-cause fix.

### Final gateway acceptance test

- UART TX: 4,930,500 bytes.
- UART RX: 4,930,500 bytes.
- PTY delivery: 4,930,500 bytes.
- Hardware relay: 4,930,500 bytes.
- Relay drain: PASS.
- Session drain: PASS.
- RDY shutdown: PASS.
- Network restoration: PASS.
- Automatic restart at sequence 172855: PASS.
- Subsequent shutdown at sequence 173593: PASS.
- No residual UART bytes observed after restart.

### Remaining work

- Integrate the daemon with systemd.
- Investigate Qualcomm SPI timeouts and USB FunctionFS warnings.
- Implement bounded in-session recovery of ambiguous SPI transfers.
- Validate crash recovery during active UART traffic.
- Improve transport throughput and loaded latency.
- Build missing Linux traffic-control kernel modules.
- Integrate and validate a physical LTE modem and eSIM.

## v0.23 systemd readiness

The installed service was already active as Type=exec at baseline
01a0d79. The tracked unit uses Type=notify, restricts notifications to
the main process, and bounds startup to 30 seconds. The daemon sends
READY=1 after transport initialization and PTY publication, then sends
STOPPING=1 when graceful drain starts. Standalone invocation continues
to work without NOTIFY_SOCKET.

- Default RDY and legacy builds with warnings treated as errors: PASS.
- systemd-analyze verify of the unit against the newly built binary:
  exit status 0. The host emitted a permissions diagnostic for an
  unrelated installed unit.
- Notification tests on filesystem and abstract Unix sockets: PASS.
  Invalid or unavailable sockets failed, standalone mode succeeded,
  and a daemon failing to open SPI sent no readiness notification.
- Transient user systemd test with a harness calling the daemon's
  notification code: readiness, restart after SIGKILL and stop via
  SIGTERM all passed.
- System-wide installation and hardware-backed lifecycle tests remain
  pending. The SSH session cannot run the required privileged commands
  non-interactively. The running service was left in place.

## v0.30 reproducible modem daemon staging

Added a build target with explicit transport header dependencies and an
install target that stages the production daemon and unit under DESTDIR.
Installation copies files only. Activation remains a separate systemd
operation and requires administrative approval. Simulation scripts and
fixtures are excluded from the staged installation.

Two clean default builds on the board compared byte for byte. Staging
installed only the expected files with modes 0755 and 0644, and both
files matched the build outputs. Production deployment remains pending.

## v0.29 transport diagnostics

Added an unprivileged status command for service state, restart count,
readiness protocol and endpoint presence. It queries systemd and the
local PTY entry without retrieving journal or modem data. The live
baseline reports active, endpoint present and readiness unavailable.
Stubbed systemd tests passed for the notify protocol and failed state.
An isolated mount with an empty device directory verified the missing endpoint failure.

## v0.26 configurable AT/PPP profile

Added an AT/PPP connection helper that validates a supplied APN, checks
SIM readiness and rejects PIN and PUK states before dialing. The
existing lab chat profile remains the default for gateway scripts.
PTY tests using the real chat utility passed for two APNs, SIM READY,
SIM PIN, SIM PUK and invalid APN inputs. Physical modem and SIM
validation remain pending.

## v0.24 bounded SPI retry

The firmware caches its reply for the last applied UART sequence.
The host can resubmit the identical SPI frame once after an
ambiguous timeout or signal interruption. It still requires a fresh
RDY edge in RDY mode and advances the sequence only after receiving
a valid reply. Short transfers and other I/O failures remain fatal.

Default and legacy builds passed. A mocked ioctl test verified an
identical frame was replayed, a cached response advanced the sequence
once, and repeated timeout or other I/O failures stopped the exchange.
Board fault injection, active traffic crash recovery and runtime PM
validation remain pending. The live SPI controller was left untouched.

## v0.27 isolated routing and v0.28 network-plane regression

Added a repeatable network fixture with private client and uplink
namespaces, veth pairs, DHCP and DNS, forwarding and source NAT. The
client uses the leased route and DNS options to locate a test HTTP
server. The server verifies that the observed source is the translated
gateway address. Two consecutive runs passed on the board without
changing the host network, USB interface or services.

The fixture uses veth for the uplink. The hardware PPP relay, USB
reenumeration and full virtual LTE data path still need a lab run.
The unprivileged session cannot open the host PPP device.

## v0.25 loaded latency measurement

Added a repeatable comparison of idle and download-loaded RTT with
download throughput. The test checks that the transfer spans the loaded
sample. A throttled HTTP over loopback run in a private namespace passed.
Its RTT is a harness check rather than a measurement of the LTE path.

A live veth probe confirmed that the board kernel does not recognize
fq_codel. Its kernel config also excludes CAKE, TBF and netem. No
production queue parameters were changed. Tuning and the before/after
bufferbloat comparison still require the hardware path and a supported
queue discipline.

### Queue module build

The local Linux source revision `122c2c22d838` matched the running
kernel and its installed headers. Building `sch_fq_codel`, `sch_cake`,
`sch_tbf` and `sch_netem` as external modules passed compilation and
MODPOST. All four artifacts passed the kernel release check in their
vermagic. The modules were kept in the ignored build directory and
were not loaded. This checks build compatibility only.

To reproduce, use the source checkout matching the target kernel and
its matching development headers:

```sh
src=/path/to/matching-linux-source
out="$PWD/build/queue-modules"
mkdir -p "$out"
for name in fq_codel cake tbf netem; do
    git -C "$src" show "HEAD:net/sched/sch_$name.c" > "$out/sch_$name.c"
done
printf 'obj-m := sch_fq_codel.o sch_cake.o sch_tbf.o sch_netem.o\n' > "$out/Makefile"
make -C "/lib/modules/$(uname -r)/build" M="$out" modules
```

## Hardware acceptance of the staged transport and simulated gateway

Installed the staged daemon and notify unit after saving the prior pair.
Start, restart, stop and start passed on the board. The PTY disappeared
on stop. The daemon reported clean session drain and RDY stop. A client
verified 256 bytes, submitted a final byte and killed the main daemon.
Systemd restarted it automatically, the replacement PTY had no stale
input and a new client completed an echo. The final unacknowledged
byte has no delivery guarantee across this process crash.

Strict loopback verified 84,133 bytes with the SPI controller PM set to
auto (70,562 bit/s) and again with it pinned on (70,273 bit/s). Both
drained cleanly and the original policy was restored. A test-only build
reported ETIMEDOUT immediately after a successful hardware transfer
carrying UART data. The strict test still verified all 84,133 bytes and
both drains passed. This exercises an ambiguous completion, without
establishing the cause of previous controller timeouts.

All four traffic-control modules loaded and unloaded on the board.
The virtual gateway negotiated PPP over the hardware relay, passed an
Internet ping, completed logical USB reenumeration, and restored the
host network and original services. In the first run the UART TX, RX,
PTY and hardware relay totals all matched at 1,074,001 bytes.

With the original FIFO the mean idle and download-loaded RTTs were
14.8 and 606.0 ms at 24,613 download bytes/s. A separate clean gateway
run with CAKE at 160 kbit/s on both PPP interfaces measured 15.0 and
239.7 ms at 9,411 bytes/s. Shaping traded throughput for lower loaded
latency in this sample. An intermediate fq_codel run started with
residual load (601 ms baseline RTT) and was excluded from comparison.

## Configurable APN and end-to-end network acceptance

The bridge fixture now accepts UNOQ_APN to exercise the configurable
AT/PPP helper against the virtual modem. A third hardware-backed run
used a non-default test APN and negotiated PPP. After USB logical
reenumeration, a fresh virtual Ethernet client joined the lab bridge,
obtained its configuration by DHCP, fetched a known HTTP payload across
the SPI/UART PPP link, and resolved a public hostname using the leased
DNS server. The ISP side of the simulation reached the Internet over
the existing Wi-Fi uplink. The relay and session drains, RDY shutdown
and host network restoration passed. Management SSH remained reachable.

The device under test was the SPI/UART transport. SIM registration,
operator authentication and performance on a cellular radio remain
physical-hardware acceptance items.

## USB upstream selector

Added a mobile web panel and socket-activated backend for the board's
existing USB IPv4 router. The Wi-Fi action verifies the preferred
uplink and reconciles forwarding, router rules and DHCP under the lab
gateway lock. LTE is displayed as unavailable.

HTTP tests in a private network namespace passed for rendering,
status, repeated Wi-Fi selection, missing uplink, lock contention,
cross-origin protection and the absent LTE action. Forwarding and
nftables were exercised in the namespace with a systemctl test double.
A separate socket-activation test served the page successfully. A
read-only live check confirmed Wi-Fi, forwarding, USB routing rules,
masquerade and DHCP on the board. Persistent installation and direct
testing on iPad Safari remain pending.

## Wi-Fi configuration page (pre-deployment)

Added USB panel controls for NetworkManager station profiles. A fresh
scan on the board succeeded. A read-only live inventory returned access
points, profiles and connection details without requesting saved secrets.
Local HTTP and simulated NetworkManager tests covered scan, radio,
connect, disconnect, forget, autoconnect, IPv4 edits, rejected requests,
and saving or discarding a temporary profile after activation.

Tests did not switch or remove the board's live Wi-Fi connection. Safari
on physical hardware and real association using the web form remain
deployment acceptance checks. The panel was not installed or started.

## English web interface

Translated both USB management pages and the user-facing backend
messages to English. Updated the HTML language metadata, README link
label and HTTP regression assertion to match. No API paths, request
fields, network operations or access controls were changed.

Staged diff review, whitespace checks and Python syntax validation
passed. The HTTP regression suite and browser acceptance checks were
not run in this MCP session.
