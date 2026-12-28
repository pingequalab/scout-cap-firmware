# Scout Cap through CardputerZero GPIO in Quartermaster

I built a separate Scout Cap transport for Quartermaster so the C5 can communicate through the CardputerZero top connector while the GNSS receiver keeps its existing connection. I am documenting the host changes, wire protocol, checks and remaining limits here so another maintainer can reproduce the integration without reconstructing the development history.

This is an engineering reference for one reviewed CardputerZero profile. It is not a claim that an arbitrary Raspberry Pi, kernel, Scout revision or factory firmware will work with the same settings. The tested seated path uses Quartermaster's **GPIO FLOW** image. PINGEQUA's factory images remain separate firmware choices.

**Historical acceptance record:** the versions, image digest and physical results below describe the original FLOW2 integration. The [1.5.12 follow-up](#14-quartermaster-1512-follow-up) links the newer channel coordinator and separate Companion contribution. Those changes do not replace the original acceptance evidence or turn this document into a Companion migration instruction.

**Current installation:** for Quartermaster 1.5.15, choose **Scout Cap Companion**, use the
[official Scout Cap v0.4.1 image][scout-041] and follow the
[Companion installation guide][qm-1515-companion]. Host GPIO setup remains separate, and existing
FLOW2 installations are not migrated automatically. The [1.5.15 follow-up](#15-quartermaster-1515-follow-up-2026-12-28)
distinguishes current instructions from this historical record.

## 1. Scope and source revisions

I distinguish three firmware paths because they can share command names and hardware without sharing a transport.

| Path | Firmware and physical link | What I can claim |
| --- | --- | --- |
| Legacy factory check | PINGEQUA `1.1.0`, prepared GPIO UART at 115200 baud | A short identity check completed with GPS and display working. Quartermaster does not import factory scan records or operate a factory ESP-NOW hub through this path. |
| Quartermaster seated node | `1.3.2-scout-gpio-exp.3`, capability `gpio-flow2`, prepared GPIO UART at 38400 baud | This is the FLOW path described below. Local scanner recordings, a normal cold boot and application reconnects are documented for one reviewed setup. |
| PINGEQUA multiprotocol core at the original review | `esp32-c5-companion` `v0.2.0`, Scout board overlay | Its Quartermaster v1 adapter is source available. Its README places Quartermaster host validation in a future stage. I have not qualified that image as a replacement for the FLOW image. |

The [Quartermaster acceptance record][qm-acceptance] covers the development host application `1.5.7~rc1`, the regular `1.5.7` package with persistent setup, and a narrower `1.5.8` release-candidate check. I use the [later implementation snapshot][qm-source] for the host recovery behavior described in section 8. The C5 image and its checksum remain independently identified below. An application update and a C5 firmware update are different operations.

| Reference | Immutable revision |
| --- | --- |
| This repository's firmware/release documentation | [`a75decfa40c0460175905d20198c7ed635d31fea`][upstream-source] |
| Active PINGEQUA multiprotocol core | [`c09a279284af36f067e3c6e422f6c4f0a7e4eba6`][companion-source] |
| Published Quartermaster acceptance baseline | [`0bde4b292c0a97ebe2ac9ead6d8d2b1068f81592`][qm-baseline] |
| Consolidated Quartermaster hardware acceptance record | [`9521950719d1d30d9e9064efa67609badc63879d`][qm-acceptance] |
| Quartermaster host implementation used for this note | [`fec76059787eee75f033240bd8ce8a950d695b43`][qm-source] |
| Raspberry Pi firmware UART driver implementation | [`2ce6281c8e148e1b42e9eafa5826a3b5b8afc557`][rpi-uart] |

I include a [machine-readable acceptance contract](cardputerzero-quartermaster.json) beside this note. It records the scope and evidence levels; it is not an installer, firmware manifest or permission to bypass runtime checks.

## 2. Hardware routes and ownership

The Scout has two independent serial paths. GNSS data does not have to travel through the C5. A working GPS fix therefore says nothing about whether the C5 is connected.

```mermaid
flowchart LR
    subgraph cap[Scout Cap]
        c5[ESP32-C5 running GPIO FLOW]
        gps[ATGM336H GNSS]
        supply[Top connector supply]
    end
    subgraph host[CardputerZero]
        uart[Prepared firmware UART ttyRFU0]
        lease[Exclusive Scout connection lease]
        reader[Existing GPS reader and history]
        manager[Shared top supply manager]
        app[Quartermaster node and recording lifecycle]
    end
    uart -->|EXT 13: host BCM7 TX to C5 GPIO6 RX| c5
    c5 -->|EXT 5: C5 GPIO7 TX to host BCM22 RX| uart
    gps -->|EXT 14: GNSS TX to host BCM15 RX| reader
    reader -->|EXT 12: existing host BCM14 TX to GNSS RX| gps
    manager ---|EXT 6 and 4: power and ground| supply
    lease --- uart
    lease --- manager
    app --- lease
    app --- reader
```

The GPS return arrow shows the existing physical route, not a new command sent by this integration. The C5 connector does not reopen or configure the GPS port. The supply line is shared: Scout can retain an already-on rail, but cannot cut a rail still owned by GPS or another accessory. There is no seated USB connection in this diagram.

The following contact numbers refer to the **14-contact Scout/Cardputer EXT connector**. `BCM` refers to the Raspberry Pi numbering used by this CardputerZero implementation. ADV labels are shown only to relate the manufacturer's drawing to the connector. They are not interchangeable with BCM numbers or a Raspberry Pi 40-pin header position.

| EXT contact | Scout signal | Cardputer ADV label | CardputerZero mapping and ownership |
| --- | --- | --- | --- |
| 13 | C5 GPIO6, UART1 RX | G5 | Host BCM7 TX, owned by the prepared firmware UART |
| 5 | C5 GPIO7, UART1 TX | G6 | Host BCM22 RX, owned by the prepared firmware UART |
| 14 | GNSS TX | G15 | Host BCM15 RX, retained by the existing GPS path |
| 12 | GNSS RX | G13 | Host BCM14 TX, retained by the existing GPS path |
| 6 / 4 | Cap supply / ground | 5VOUT / GND | Existing top supply and common ground |
| 3 | C5 reset control through Q_RST | G4 | BCM23; this transport does not drive it or use a reset pulse for reconnecting |

The [manufacturer's hardware reference][product] supplies the connector mapping. The [Quartermaster host guard][qm-gpio] and [C5 UART adapter][qm-uart] are the implementation sources for the directions actually used here. I do not infer direction from a connector's TX/RX label alone.

I keep these electrical boundaries explicit:

1. Use the specified power contacts for the cap supply. A 5 V power contact is not evidence that a GPIO or UART signal tolerates 5 V. This integration does not qualify another voltage, supply injection or level-shifter arrangement.
2. Keep the C5 TX pin high impedance at boot. Attach it only for a validated transport session and release it on close, expiry or failure. Do not drive the host receive contact as an output.
3. Keep the host display on its existing SPI CS0 route. The unused CS1 allocation has to release BCM7 before the UART can own that pin. An accessory or overlay cannot simultaneously claim the same pins.
4. Retain the GPS UART, GPS source, working baud rate and clock configuration. The C5's 38400 setting is not a GPS baud-rate recommendation.
5. For the Quartermaster procedure, power the host fully off before seating or removing the cap, flash while detached over USB, and leave Scout USB unplugged while seated. Current PINGEQUA documentation describes protected dual-power arrangements on specified hardware. I have not extended Quartermaster's physical acceptance to simultaneous seated USB operation on CardputerZero.
6. I have not established an additional current allowance for a full set of USB accessories. A passed adapter replug in the documented arrangements is not a power qualification for every hub, cable, battery or load.

The [M5Stack host documentation][m5] distinguishes a software shutdown from moving the physical power switch off. That matters when a test requires a real cap power cycle. The transport never substitutes a GPS rail toggle or an automatic reset for that step.

## 3. Why I used a separate bounded transport

The pin mapping is only one part of the problem. The reviewed CardputerZero path uses Raspberry Pi's `rpi-fw-uart` driver and appears as `/dev/ttyRFU0`. Its source defines a 32-slot FIFO and a 50 ms receive polling interval. A conventional serial stream can deliver more bytes than that receive path retains between polls. Increasing a Python read buffer does not enlarge the firmware FIFO. [Driver source][rpi-uart]

That explains a design constraint, not the cause of every observed disconnect. A short factory PONG fits the identity check; a longer identity line, scan record or burst of several records needs a different delivery contract. I chose a request/reply wrapper with **one outstanding request** and a **31-byte maximum reply**. The host asks for each fragment and consumes the complete reply before sending another request. [Host exchange][qm-poll], [wire codec][qm-wire]

I tested the current FLOW image at **38400 baud, 8 data bits, no parity and one stop bit**. There is no RTS/CTS flow control and no XON/XOFF flow control. The host uses raw terminal settings, so newline conversion, echo and canonical input processing do not alter frame bytes. The host writes a 24-byte request as four-byte bursts with a one-millisecond gap, within one overall transaction budget. The serial descriptor is nonblocking for the read path. [Managed connector][qm-managed], [host environment][qm-gpio]

The factory firmware and the current multiprotocol core use different protocols. At the pinned companion revision, `proto_qm.cpp` writes ordinary `@...*HH\n` lines of up to 240 bytes. The Scout board overlay identifies itself as `scout-cap`, while the accepted Quartermaster FLOW profile expects `scout-c5`, the exact FLOW firmware version and `gpio-flow2`. The adapter also returns `unsupported` for the hub/pairing command group. Recognizing `#HELLO` or producing `@W` records therefore does not establish FLOW transport, identity, hub or geotagging compatibility. [Companion adapter][companion-qm], [Scout overlay][companion-board], [Quartermaster profile][qm-profile]

PINGEQUA's [C5+ specification][companion-spec] allows an explicitly negotiated raw-stream extension. That is a possible future integration point. It is not what the existing FLOW image does: FLOW starts on its reviewed 38400 GPIO profile, rather than negotiating a change from a factory 115200 session. A future adapter needs its own negotiation, bounded replies, identity and acceptance tests. I would not make a current factory image connect by weakening Quartermaster's allowlist.

## 4. The reviewed host setup

The accepted software profile is `cm0-rpi-fw-uart-38400-v1`. It checks Compute Module 0 Rev 1.0, kernel `6.18.39+rpt-rpi-v8`, the reviewed CardputerZero v5 display overlay, firmware UART overlay, boot configuration and reservation overlay. These values describe a board-specific integration; they are not generic Raspberry Pi setup values. [Setup helper][qm-setup], [trial/profile inputs][qm-trial], [setup manifest][qm-setup-manifest]

The reservation overlay retains the display's CS0 on BCM8, removes BCM7 from the SPI chip-select pin group, and disables the unused `spidev1` and `/gpio-spi-cs` paths. The host then creates the firmware UART with TX on BCM7 and RX on BCM22. The reviewed configuration also includes `isp_use_vpu0=1`. I apply that combination through the checked helper and a controlled boot, never by loading an overlay during a drive. [Reservation source][qm-reservation], [trial suffix][qm-trial]

Installation of the application does not enable this setup. The user explicitly requests it. The helper records the original boot file and owned artifacts before enabling the route; the application later requires a root-owned profile marker at `/etc/quartermaster/scout-gpio.json`. That marker authorizes an attempt. It does not prove the cap is present, the UART opened, or GPS has a fix. Each connection rechecks the running platform, pin/display binding, clock and exclusive serial ownership. [Profile reader][qm-profile], [connector][qm-managed]

The interface ownership rules are:

| Resource | Owner and release behavior |
| --- | --- |
| `/dev/ttyRFU0` | One Scout connection lease. Close or failure releases that lease. |
| Existing GNSS port | Existing GPS reader. Scout connection and status pages do not open it a second time. |
| Top supply | Shared rail manager. Scout retains an already-on rail and releases only its own reference. |
| Display and input | Normal application lifecycle. Scout setup must preserve the display binding before a connection is allowed. |
| Generic USB/ESP32 nodes | Their existing transport and discovery paths. A generic C5 is not renamed Scout merely because the chip matches. |

The Scout-specific setup, GPIO connector and flashing profile are gated to the CardputerZero application. Waveshare DIY and other host profiles do not acquire this GPIO path. Their generic node support remains separate. [Scout guide][qm-scout-guide], [node manager][qm-nodes]

## 5. Firmware identity and image selection

The image accepted by this GPIO profile has the following manifest values. I include the actual image identity because a successful flash of another Scout build is not evidence for this transport.

| Field | Value |
| --- | --- |
| Node firmware | `1.3.2-scout-gpio-exp.3` |
| Board | `scout-c5` |
| GPIO transport | `scout-gpio-poll-v2` |
| Required capability | `gpio-flow2` |
| C5 link baud | `38400` |
| Flash target | ESP32-C5, 4 MB, DIO, 80 MHz |
| Merged image | `quartermaster-node-1.3.2-scout-gpio-exp.3-esp32c5.bin` |
| Merged image bytes | `1143968` |
| Merged SHA-256 | `709974203e296cf7df11ff3b878b60341d94879fa4ee31318f77a5c3f501b7a3` |
| Application offset | `0x20000` |

The [bundled manifest][qm-manifest] is authoritative for offsets, image slices and hashes. In particular, the FLOW application offset is not the `0x10000` application offset in PINGEQUA's factory release map. Do not combine one project's application binary with the other's partition table or flashing instructions.

The managed connection verifies the native identity, firmware, chip/flash/PSRAM fields, board name, capabilities, country and idle state after opening the physical session. It compares the identity record with HELLO and can require a specific previously reviewed factory identity. A saved display name is not an identity. A ROM chip check only proves ESP32-C5, not that a blank board is Scout. [Identity checks][qm-managed]

## 6. FLOW2 framing and state machine

The [wire implementation][qm-wire], [portable engine][qm-engine] and [host implementation][qm-poll] define the protocol. I summarize the fields here so maintainers can reason about it without assuming that the native text protocol is also the physical GPIO protocol.

### Physical frame

| Item | Contract |
| --- | --- |
| Byte order | Little-endian integers |
| Decoded header | Byte 0: version nibble `2` and kind nibble; bytes 1 through 4: nonzero session; bytes 5 through 6: sequence; byte 7: fragment |
| Request payload | 6 bytes; decoded request totals 16 bytes with CRC |
| Request wire encoding | `~`, 22 URL-safe Base64 characters without padding, LF; exactly 24 bytes |
| Reply payload | 21 bytes; reply totals 31 binary bytes with CRC and has no newline terminator |
| CRC | CRC-16/CCITT, polynomial `0x1021`, initial `0xffff`, no reflection or final XOR |
| Outstanding work | One physical transaction per port |
| Deadline | 500 ms for the complete request and reply, not 500 ms per fragment read |

CRC detects corruption. It does not authenticate a device or encrypt observations. The parser checks the canonical encoding, frame size, padding, kind, session, sequence and fragment. A surplus byte after a complete reply is an error. Binary replies must not be passed through a line reader.

| Kind pair or command | Value | Purpose |
| --- | --- | --- |
| OPEN / OPENED | 1 / 2 | Begin a session and report transport limits, uptime and optional reset metadata |
| POLL / DATA | 3 / 4 | Request and receive one record fragment |
| ACK | 5 | Acknowledge the complete record and obtain the next DATA or EMPTY atomically |
| EMPTY | 7 | No current record, with uptime/queue/exhaustion information |
| STATUS / STATS | 8 / 9 | Read device counters |
| CLOSE | 10 | End the session without a reply |
| CLOCK / TIME | 11 / 12 | Obtain a bounded uptime sample |
| COMMAND | 13 | Deliver a six-byte fragment of a native command envelope |
| COMMAND_ACK / COMMAND_ACCEPTED | 14 / 15 | Intermediate-fragment or complete-command transport acceptance |

Kind 6 is reserved. OPENED reports the 240-byte maximum native line, 16 queue slots and four reserved control slots. Its reset metadata is optional by format. Firmware identity is verified by the native exchange afterward; a reset-reason value alone is not an identity or a diagnosis of a later disconnect.

### Host sequence

1. Validate the exact host profile and acquire the serial lease while preserving GPS ownership.
2. Verify that the input is quiet. Ordinary connect refuses unexpected stale bytes instead of treating them as a new greeting.
3. Choose a fresh nonzero session ID and send OPEN. Verify the complete OPENED reply before sending anything else.
4. Submit the native HELLO command through COMMAND fragments. Verify transport acceptance and then the native application acknowledgement, identity and HELLO records.
5. Expose a connected node only after these checks pass. Scanner/hub settings and channel plans remain application operations.
6. Poll complete records, acknowledge them, and preserve the next reply's timestamps when ACK prefetches another record.
7. On orderly shutdown at a known frame boundary, send silent CLOSE and release ownership. On ambiguous I/O, stop writing and quarantine the connection.

The C5 UART adapter keeps TX high impedance until a validated request requires a reply. During an active lease it keeps TX attached rather than detaching after each fragment. The published factory check observed a trailing byte when TX was released; FLOW treats release as a session boundary and does not accept that byte as in-session traffic. Expiry, close, failure and USB takeover release TX. A device-side UART write/drain failure disables that UART adapter until restart. [UART adapter][qm-uart], [factory check][qm-scout-guide]

### Record and command envelopes

A DATA envelope starts with encoded length (`u16`), serialization uptime (`u32`), first-served uptime (`u32`) and native observation uncertainty radius (`u32`). The following bytes encode one complete native line. Unknown uncertainty is `0xffffffff`. Each DATA reply contributes 21 envelope bytes; only the last fragment may have zero padding.

ACK includes the completed record sequence, last fragment and CRC of the whole unpadded envelope. The engine requires all fragments to have been served before accepting it. A native command envelope instead contains line length, line CRC, two reserved zero bytes and the line, delivered in six-byte COMMAND fragments. COMMAND_ACCEPTED means that the transport accepted the command; it does not replace the native application's success/error acknowledgement. [Engine][qm-engine], [host client][qm-poll]

The compact codec preserves the original native line, including source identity and exact fields. It uses an opaque form when a line cannot use a canonical compact representation. I do not truncate network names or fabricate a simpler record to make it fit. [Codec][qm-codec]

The portable engine can recognize an exact duplicate poll or most-recent ACK and answer consistently. The production host still does not retry a physical transaction whose write or reply outcome is uncertain. Those are separate properties.

## 7. Flow control, time and GPS placement

### Capacity is bounded

The portable engine has 16 record slots. Data can occupy at most 12; control can occupy at most 15, subject to total free capacity. It chooses at most four control records before waiting data, and does not interrupt a record already being served. It assigns record sequence numbers when selecting records so priority service does not create out-of-order transport sequences. All calls into the portable C API require external serialization. [Engine][qm-engine], [C wrapper][qm-wrapper]

The upstream backlog and relay admission code also matter. A relay frame is accepted only after the corresponding storage has been reserved. A full queue is backpressure; it must not be reported as successful forwarding unless the record is retained. I preserve source identity and observation age across that queue. Teardown can abandon queued work, and the counters expose that separately. [Backlog][qm-backlog], [uplink][qm-uplink]

There is a 30-second idle lease. The UART task calls the expiry tick even when no request arrives. Each new session has a generation, and producers submit the generation they originally observed; an old producer queue cannot contribute a stale record to a replacement session. A session can serve at most **65,535 native records**, including native control/status records, and has an independent **65,535-command** sequence limit. Neither sequence wraps. Automatic session renewal is not implemented, so a long or busy drive can reach a real session limit. [Engine][qm-engine], [host client][qm-poll]

A nominal 50 ms reply interval with 21 payload bytes gives an arithmetic ceiling of 420 payload bytes per second before envelope, status and command overhead. That is not a measured rate of useful networks. The published idle run reports a median transaction near 59 ms, but its transaction count also includes deliberate idle pauses. I do not turn either number into a promise about cluster size or sustainable RF load. [Published protocol discussion][qm-public-protocol]

### A received record is not automatically a geotagged record

The GPS position at delivery can be wrong for an observation that waited in a queue. I retain an observation-time interval rather than substituting the current position.

1. A local Wi-Fi scan records its start and finish and reports a midpoint with a symmetric uncertainty radius.
2. FLOW carries serialization and first-served uptime, with the native uncertainty. The host retains the request, reply, later-fragment and acknowledgement timing.
3. The host combines those bounds with the native record age and an explicit clock-rate assumption. The selected profile supplies a 10,000 ppm bound; this is an acceptance assumption, not an oscillator measurement.
4. Placement requires a fresh clock sample, observation age no greater than 15 seconds, interval width no greater than one second and valid covering GPS history.
5. Unknown or insufficiently bounded timing remains unplaced. A scan SDK timeout makes later local Wi-Fi timing unknown until the node restarts.

The host policy permits historical placement explicitly; the generic policy has no default clock-quality claim. The uncertainty field is a radius, while the host's one-second placement limit is the total interval width. Mixing those two meanings would understate error. [Whole-record/age adapter][qm-port], [approved profile][qm-profile], [published timing discussion][qm-public-protocol]

BLE callbacks and the legacy wireless relay records do not provide a complete capture-time interval on this GPIO route. Their counts/detections can be visible while their observations are unplaced. **GPS-tagged wireless relay recording is still a blocker for calling the GPIO hub fully accepted.** I have not solved that by using the hub receipt position, and I have not changed ordinary USB-node placement as part of this transport. [FLOW guide][qm-flow]

The node manager also fences each recording with a generation. When a transfer fails, complete records previously accepted for that recording can still be delivered to its sink; an incomplete record is discarded. A concurrent stop or a newly started recording cannot inherit the previous generation's callback. [Node manager][qm-nodes], [recovery regression tests][qm-recovery-tests]

## 8. Failure handling and explicit recovery

The host treats a partial write, malformed reply, wrong identity/sequence, extra bytes or expired transaction as terminal. It closes the connection and marks it for recovery. It does not resend the request, send the remaining suffix or try a reset while the outcome is ambiguous. Other Wi-Fi radios and the GPS reader can continue independently. The cached UI distinguishes a previous verified sample from a live link. [Exchange][qm-poll], [managed connector][qm-managed], [status UI][qm-status-ui]

### Host clock checks are separate from UART exchanges

The periodic host guard verifies routing and the clock used by the GPIO UART before starting a wire transaction. A slow read-only clock query is not itself proof that routing changed. The later host implementation retries only `TimeoutExpired` from that query: at most three attempts of 0.4 seconds, with two 0.05-second waits. It still rejects an incorrect clock value or changed pin/display/GPS configuration. It checks cancellation before and after the query and at the transaction boundary. [Managed connector][qm-managed]

This clock is not the system date/NTP state used by HTTPS uploads. Fixing a UART clock-query timeout and synchronizing the calendar clock are unrelated operations.

The write path uses the remaining **original 500 ms transaction budget**. It does not impose a fresh half-second budget on every four-byte burst. A serial timeout or short write stops the request immediately. Read-only host-query retries must never become serial-request retries.

### Recover C5

After saving and leaving Wardrive/Recon, the user can choose **Recover C5** from the Scout connection page. The later host implementation does the following:

1. Require the interrupted/quarantined state and exclusive ownership of the reviewed UART.
2. Keep the existing power reference and host/GPS checks in force.
3. Wait about 32 seconds without sending UART requests, so an active 30-second firmware lease can expire.
4. Require the host's pending transmit count to remain exactly zero. Unknown or queued output aborts recovery.
5. Read only a bounded stale tail: reject if accumulated input exceeds 256 bytes, with individual reads of at most 32 bytes and no more than 800 wait iterations. The overflow check follows each read, so an overflowing attempt can consume up to 288 bytes before aborting. Require at least a quiet final second. Reject a frozen or backwards monotonic clock.
6. Use a fresh session ID and redo OPEN plus native identity, firmware and idle-state checks.
7. Clear the recovery mark only after that new connection is verified. Cancellation or failure retains quarantine and releases only the resources this operation owns.

Recovery performs no reset, flash, live overlay change or GPS reconfiguration. Wardrive, Recon and flashing block it. The UI's **Last fault** uses fixed categories for clock/host checks, writes, replies and session exhaustion rather than exposing arbitrary raw exception text. [Connector][qm-managed], [port cleanup][qm-port], [UI][qm-status-ui], [tests][qm-recovery-tests]

Waiting cannot fix every failure. If the device UART adapter disabled itself after its own transmit failure, it needs a restart. A partially transmitted first OPEN can also leave a parser prefix before a lease was ever active; there is then no active lease whose expiry clears that prefix. Recovery can fail safely in both cases. The fallback is save, quit and a full physical power cycle with charging/powered accessories disconnected and Scout USB empty. Do not try a guessed delimiter or automatically replay the ambiguous bytes. [UART adapter][qm-uart], [parser reset/expiry][qm-wrapper], [recovery tests][qm-recovery-tests]

## 9. Scanner, dedicated hub and band choices

I keep **Scanner** and **Hub** as distinct roles. Scanner uses the C5 locally; Hub dedicates its radio to receiving/relaying paired Quartermaster wireless nodes and does not simultaneously scan locally. Selecting Hub does not prove that a remote node is paired, admitted or forwarding.

| Choice or indicator | Meaning and limit |
| --- | --- |
| Scanner / 5 GHz | Local C5 Wi-Fi plan is limited to supported 5 GHz channels, subject to country and global selection. |
| Scanner / 2.4 GHz | Local C5 Wi-Fi plan uses supported 2.4 GHz channels. |
| Scanner / both | The single C5 radio visits its supported bands over time. This is not simultaneous reception on both bands. |
| 6 GHz | The C5 is not a 6 GHz receiver. A separate capable USB radio is required. |
| Dedicated Hub | No local Wi-Fi scan. Remote Quartermaster-node traffic is a distinct function with separate pairing and timing requirements. |
| Live Wardrive node count | Counts participating scanners, including confirmed remote scanners. A relay-only hub is excluded. |
| Saved role or band | A preference, not evidence of a live transport or a contributed record. |

Existing USB adapters retain their own coverage when Scout or a peer connects. A generic USB-connected ESP32 hub and the seated Scout use different host transports even if they expose the same node-management concepts. Quartermaster's wireless protocol is not established as interchangeable with PINGEQUA/Evil ESP-NOW frames simply because both use ESP-NOW. [Node planning and roles][qm-nodes], [FLOW guide][qm-flow]

The native core and host suites exercise hub/relay behavior with injected traffic. Physical remote-node traffic, sustainable peer count and GPS-tagged relay output remain unaccepted on this GPIO path. I would keep those limits visible rather than describe the general node limit as a tested GPIO cluster capacity.

## 10. Repeatable installation and rollback

These are the supported workflow boundaries, not a general-purpose boot-file recipe. Use the [complete Quartermaster installation guide][qm-flow] with the matching package and the checked host profile.

1. Stop/save, leave Recon and close Quartermaster. Preserve a verified full-flash backup of the Scout first if the existing firmware/settings must be recoverable. The application's first-install operation is not a full-flash backup tool.
2. Power the host fully off before detaching Scout. Boot the CardputerZero alone with the application closed.
3. Run the helper's read-only preflight in a Linux terminal on that host:

   ```sh
   sudo python3 /usr/share/APPLaunch/apps/quartermaster/tools/scout_gpio_setup.py --check
   ```

   On a fresh compatible host, success reports `configured_for_next_boot: false` without a `FAIL` message. `false` means the optional route is not enabled yet. It does not mean the preflight failed. The check does not identify the cap or prove GPS reception.
4. If the profile passes, explicitly stage the persistent setup:

   ```sh
   sudo python3 /usr/share/APPLaunch/apps/quartermaster/tools/scout_gpio_setup.py --enable
   ```

   The first successful enable on a fresh compatible host reports `configured_for_next_boot: true` and `reboot_required: true`. Repeating enable after that configuration has booted can report it is already enabled and `reboot_required: false`. The helper preserves the original boot file and owned setup receipt. It does not reboot, open the UART or apply an overlay live. Existing one-boot trials, customized/unowned setup files or mismatched assets are refusal conditions, not instructions to delete those files manually.
5. Keep Scout detached. Connect its own USB-C data socket to a CardputerZero USB host port. In Quartermaster use **Node > Flash a node**, select the native USB device and the explicit **Scout Cap GPIO (experimental)** profile. A board without Quartermaster offers **Install**. A recognized node changing from the USB image family to GPIO requires **First install**, not **Update**; this replaces its firmware and settings. A PC can also be the flashing host; the physical separation is the same. Do not choose the separate **Scout Cap USB** image for seated operation.
6. Check the target/profile before confirming. First install replaces the C5 firmware/settings; an ordinary matching-profile update preserves that family. The flasher checks the chip and native USB path and refuses GPS-marked ports. It does not erase the host's saved drives.
7. Wait for verification and reboot. The native C5 USB reset path uses the supported watchdog reset when necessary; if a detached board remains in download mode, a USB unplug/replug is a separate restart check. A verified flash is not yet a GPIO acceptance result.
8. Close the app, unplug Scout USB, fully power the host off, seat the cap and boot normally. Keep Scout USB empty. Check the launcher/display, then GPS in Hardware, then **My nodes > Scout Cap > Connect C5**.
9. Add the verified node once, choose Scanner and the desired bands, perform a short recording and inspect the saved result before using another accessory arrangement.

I do not support flashing the C5 through the seated GPIO route. The CardputerZero can perform the flash, but it does so over a USB data cable while the cap is detached. [Flasher workflow][qm-scout-guide], [GPIO image manifest][qm-manifest]

The manufacturer's native USB interface is Espressif USB Serial/JTAG `303A:1001`. That USB ID and a successful ROM chip check are shared with other Espressif boards, so neither independently identifies a Scout. If automatic download entry fails, the [official recovery instructions][factory-flasher] specify a detached cap: unplug its USB cable, hold the top pinhole **BOOT** button on GPIO28, reconnect USB while holding it, then release BOOT and connect the flashing tool. The board has no physical RESET button. Select the intended Quartermaster GPIO image after recovery entry; entering ROM download mode does not select a firmware profile.

For the original PINGEQUA firmware, use the [official firmware repository and releases][upstream-home] and [official web flasher][factory-flasher]. The [product page][product] identifies the hardware and connector. Restoring a factory image restores its factory protocol and partition layout; it does not make it a FLOW node. Keep the selected image's instructions and checksums together.

To disable the host route, stop all recordings and serial users, close the application and run:

```sh
sudo python3 /usr/share/APPLaunch/apps/quartermaster/tools/scout_gpio_setup.py --disable
```

For unchanged owned files, the helper restores the original `config.txt` byte for byte and removes only its matching reservation/marker. It retains the backup and receipt under `/var/lib/quartermaster/scout-gpio-setup`. It does not erase the Scout or drive data, and does not unload an active UART live. Reboot manually when the result requires it. If files changed or ownership is uncertain, preserve them for review rather than overwriting them. [Setup/rollback implementation][qm-setup]

If the launcher fails after a host change, power off and test the host without Scout. If normal access returns, use the guarded rollback. If the host cannot boot or be reached, use a reviewed offline recovery of the saved boot configuration. Repeated C5 flashing does not repair a host pin/display conflict.

## 11. Evidence and acceptance checklist

I use the published record for the following physical claims. It contains results for one cap and one prepared CardputerZero, not raw captures from other users. [Published acceptance record][qm-acceptance]

| Check | Published observation | What it does not establish |
| --- | --- | --- |
| Factory `1.1.0` check | GPIO identity verified; GPS fix and normal display/controls retained | Factory scan records or a factory hub in Quartermaster |
| FLOW cold start and idle | Five minutes, 2,346 valid replies, no invalid frames/timeouts and no observed C5 restart during that check | Long-term reliability or another board/kernel |
| Mixed scanner recording | 6 minutes 6 seconds; Scout count stayed at one; GPS remained locked; one MediaTek `0e8d:7961` USB Wi-Fi device was removed/reconnected; save completed | All USB ports loaded, every driver or a sustainable hub rate |
| Saved file | 283 valid coordinate-bearing rows, no malformed rows and no recorded GPS loss | Attribution of individual WiGLE rows to Scout; the output combined receivers |
| Regular `1.5.7` setup and restart | Saved data/configuration hashes retained during installation; owned trial cleanup completed; persistent setup checks passed; one normal cold boot with Scout seated passed | A fresh installation on arbitrary host versions or repeated cold-boot endurance |
| Regular application reconnects | Two complete close/reopen/reconnect cycles passed without new application errors | Automatic connection without an explicit user action |
| Regular application, Scout and internal radios | A 30.4-second recording saved 108 valid coordinate-bearing rows with no recorded GPS loss or scan errors | External USB load or long-running behavior |
| Regular application with two tri-band USB adapters | A 6 minute 48 second recording saved 256 valid rows: 156 Wi-Fi and 100 Bluetooth, representing 91 distinct Wi-Fi and 51 Bluetooth devices. Scout source counters recorded 185 observations and eight first sightings. One adapter was removed/reconnected and the operator reported the Scout remained connected | Individual saved-row attribution or an error-free recording |
| Counters from that dual-USB recording | Two usable-fix loss transitions, 7.13 seconds total unusable-fix time including any initial wait, longest gap 6.04 seconds, and 17 records skipped without a fix. Each USB adapter recorded one managed-scan failure; internal Wi-Fi recorded none. Scout processing errors were zero and the application error log did not grow | A cause for the gaps or scan failures; there is no preserved event timeline or Scout sweep-completion count |
| `1.5.8` release-candidate recording | Short ordinary recording with live Scout and GPS; 114 coordinate-bearing rows saved without malformed data | Every physical contact fault, explicit recovery under all loads or a measured discovery improvement |
| Earlier failure | No OPEN reply before a verified cold start; earlier 115200 experimental links were intermittent | A proven brownout, reset, driver scheduling cause or electrical defect |

The persistent setup and first normal cold boot were completed after the original development-profile baseline. Further cold starts, Recon, wireless hub traffic, repeated long workloads, GPS source changes and loading every USB port still need physical acceptance. The later explicit recovery action also needs broader field acceptance. Source checks or rendered screenshots do not complete those tests. I do not treat an upstream acceptance result on Cardputer ADV as an acceptance result on CardputerZero.

The dual-USB recording retained the Scout connection and saved successfully, but its GPS gaps and scan failures remain part of the result. An operator's locked-GPS indicator and the measured usable-fix history answer different questions. I report both rather than claiming that every position was usable throughout that run.

For a new board or firmware, I would record the exact versions, image digest, setup profile and test duration, then work through this sequence:

1. Confirm a normal host cold boot without the cap and retain a rollback path.
2. Flash the detached cap and verify the intended image/chip. Record the reboot result separately.
3. Cold boot with Scout seated and USB empty. Verify display, keyboard, GPS and host UART ownership before connecting the C5.
4. Verify one identity, one live connection and a recent status sample. Repeat close/reopen and reconnect without creating duplicate saved nodes.
5. Run a local scanner test on a known supported band. Check Scout-specific counters, GPS history, live scanner count and Stop + save. Inspect both data validity and source/timing evidence; a total network count alone is insufficient.
6. Add the intended USB Wi-Fi load and test one removal/replug while recording. Check C5 reset reason, link errors, GPS continuity and the saved result independently.
7. Exercise the injected transport fault/recovery cases offline first. On hardware, test only a reviewed fault procedure, then verify quarantine, explicit recovery/cancellation, ownership release and no duplicate delivery.
8. Test a dedicated hub separately with admitted remote nodes. Verify remote identities, counts, delivery/accounting, observation time, geotagging and loss under sustained load before calling that route accepted.
9. Test Recon and application handoff separately. When another launcher starts Quartermaster, verify save/quit, serial/display release, working parent input and a second launch.

For software reproduction, check out the pinned Quartermaster revision, use its [documented Python environments][qm-contributing], and run the targeted host/native suites. These fixtures inject serial I/O and clocks; they do not scan a real network or flash a board:

```sh
python -m pytest -q \
  tests/test_scout_flow_core.py tests/test_scout_poll_host.py \
  tests/test_scout_gpio_uart.py tests/test_scout_idle_serial.py \
  tests/test_scout_managed.py tests/test_scout_managed_lifecycle.py \
  tests/test_scout_managed_positions.py tests/test_scout_power.py \
  tests/test_scout_backlog.py tests/test_scout_flow_stack.py \
  tests/test_scout_recovery.py tests/test_scout_link_ui.py
```

The native fixtures require a C/C++ compiler. The reviewed C5 build recipe pins ESP-IDF 5.5.5 and CMake 4.0.3, keeps the GPIO build separate and verifies compiled-profile content against the recorded runtime reference. A runtime-equivalent rebuild can have a different diagnostic ELF identity; it is not silently substituted for the bundled image digest. [Build script][qm-build], [reference policy][qm-build-reference]

### Reproduction source map

The following links are pinned to the revisions in section 1. Start with the artifact manifest when reproducing the tested image, and with the implementation and tests when changing behavior. A source revision alone is not a replacement for the packaged binary digest.

| Question | Owning source |
| --- | --- |
| Which firmware image, flash layout and digest? | [Bundled GPIO manifest][qm-manifest], [build recipe][qm-build], [runtime reference policy][qm-build-reference] |
| Which host and boot changes are permitted? | [Setup helper][qm-setup], [profile inputs][qm-trial], [asset manifest][qm-setup-manifest], [reservation overlay][qm-reservation] |
| Which runtime marker, firmware and timing assumptions are accepted? | [Approved profile reader][qm-profile] |
| Who owns the pins, UART, supply and cleanup? | [Host environment][qm-gpio], [managed connector][qm-managed], [node port][qm-port], [C5 UART adapter][qm-uart] |
| What are the exact binary and native envelopes? | [Wire codec][qm-wire], [portable engine][qm-engine], [C API][qm-wrapper], [compact representation][qm-codec], [host client][qm-poll] |
| What happens when the queues fill? | [Backlog][qm-backlog], [uplink admission][qm-uplink], [portable engine][qm-engine] |
| How are source identity, roles and recording generations handled? | [Node manager][qm-nodes], [node port and age bounds][qm-port] |
| How does a user see a failure or recover explicitly? | [Scout status UI][qm-status-ui], [managed connector][qm-managed], [recovery tests][qm-recovery-tests] |
| Where is physical evidence, including failures and incomplete acceptance? | [Consolidated acceptance record][qm-acceptance], [original protocol discussion][qm-public-protocol] |
| What does the current factory core implement instead? | [Companion Quartermaster adapter][companion-qm], [Scout board overlay][companion-board], [C5+ specification][companion-spec] |

## 12. What I would integrate upstream next

I would keep the current multiprotocol core's behavior intact and introduce any CardputerZero support as a separately negotiated, testable transport.

| Work item | Acceptance condition |
| --- | --- |
| Identify the physical transport | A host can distinguish factory text UART, native USB and bounded GPIO transport before importing observations. |
| Bound the initial handshake | Even negotiation and error replies fit the reviewed receive path; no unsolicited startup/scan output enters it. |
| Preserve native data | The adapter preserves full records, identities and age information through fragmentation and backpressure. |
| Preserve bus ownership | Idle, invalid input, cancellation, exit and lease expiry restore quiet TX without disturbing GPS or the display. |
| Negotiate capabilities truthfully | Advertised scanner, BLE, hub, pairing and timing capabilities match implemented behavior. Unsupported operations remain explicit. |
| Qualify scanner before hub | Local scanning and save/quit pass first; remote relay and trustworthy geotagging have their own acceptance gate. |
| Keep licensing clear | Original protocol adapter work stays under its applicable license; copied implementation must retain its own notices and obligations. |

The companion project's C5+ raw-stream extension may provide a clean negotiation boundary, but its use on this host has not been implemented or accepted by this contribution. I am submitting the engineering record and constraints first so maintainers can choose that interface with the full host limitation in view.

## 13. Attribution and document boundaries

PINGEQUA Lab designed the Scout Cap and maintains its board-specific firmware work. The legacy factory tree credits 7h30th3r0n3's Evil-M5Project and PINGEQUA under its [MIT license][upstream-license]. The current companion core publishes MIT code and a CC0 C5+ specification. Quartermaster's repository carries [GPLv3][qm-license]; linked components can have their own notices, including the MIT reservation overlay. This note does not relicense those implementations or imply vendor endorsement of Quartermaster's CardputerZero adaptation.

I wrote this as an original integration note. It adds no firmware binary, serial driver, payload, automatic setup or radio operation to this repository. The linked source, explicit acceptance levels and accompanying JSON are intended to keep future implementation work from treating a proposal, cached identity or passing offline test as a live hardware result.

## 14. Quartermaster 1.5.12 follow-up

This section preserves the 1.5.12 review and submission state. The later released Companion path is described in [section 15](#15-quartermaster-1515-follow-up-2026-12-28).

The [Quartermaster 1.5.12 source][qm-1512] adds coordinated Wi-Fi channel assignments across its normal Auto and popular-channel choices. The [channel guide][qm-1512-channels] describes the full behavior. Eligible USB radios and verified native nodes receive shares within their supported and enabled bands. A dual-band receiver receives no 6 GHz assignment. Scout's selected Wi-Fi bands still constrain its work; Bluetooth and GPS keep their separate owners.

Assignments depend on fresh evidence, not just a connected-device count. Internal Wi-Fi keeps its NetworkManager and internet role, and its matching completed scan is required before its coverage removes duplicate work elsewhere. Native nodes require matching plan and status evidence. Wireless leaves need compatible coordination firmware and fresh end-to-end receipts. Older or unverified nodes can still scan independently and may overlap. Adding or losing hardware triggers reassignment, with brief overlap allowed while replacement coverage is confirmed. If remaining hardware cannot cover a channel, the application reports that limitation. These checks do not mean every channel is heard simultaneously or every network is discovered.

The [Pingequa Companion contribution][companion-contribution] is a separate draft firmware path. It adds native Quartermaster hub commands, a bounded query for the local radio's accepted country channel masks, and optional source-clock evidence for Wi-Fi observations. The query reports existing firmware policy; it does not expand the radio's capabilities or regulatory permissions. Source-clock evidence lets a compatible host evaluate delayed observations against historical GPS rather than attach the current position. Missing or excessively uncertain evidence remains unplaced. The older Companion 0.2.0 limitations described in sections 1 and 3 refer to their pinned historical source, not to this newer contribution.

The [1.5.12 Companion guide][qm-1512-companion] keeps that integration experimental and disabled by default. The distributed application uses the Python SYNC-2W transport; it does not include the timing-qualified native runtime and constrained worker launcher used in separate hardware tests. That packaged Python transport has not passed equivalent sustained-traffic acceptance. Keep a working FLOW2 installation on FLOW2 for this release. Installing the application does not flash Scout, migrate its GPIO route or approve a new host profile.

The switched top-header USB route is also unresolved. Dedicated external USB host ports remain separate from the C5 link. M5 maps the switched header D-minus path to EXT3; older Scout documentation routes that contact through the reset circuit, while newer documentation describes unpopulated or high-impedance behavior. Those references do not establish the topology of every existing Scout or stacking adapter. The host guard continues to block that route for the reviewed Scout setup. Firmware changes do not establish electrical isolation. Follow the [current wiring limits][companion-wiring] and the original powered-off seating procedure instead of bypassing the guard.

This follow-up changes documentation only. It preserves the original machine-readable acceptance contract and image checksum. The firmware contribution, host software checks, ordinary USB-radio acceptance and original FLOW2 physical tests have different scopes. None establishes sustained wireless-hub throughput, arbitrary Scout revisions or safe simultaneous use of the switched header USB pair.

## 15. Quartermaster 1.5.15 follow-up (2026-12-28)

The Companion hub contribution has been merged. Official [Scout Cap v0.4.1][scout-041], built from
`esp32-c5-companion` commit `b529da7fcae00802cc6e989720292a28fb4833b4`, already includes the native
hub commands; a separate extension build is not required.

Quartermaster 1.5.15 labels the matching installation **Scout Cap Companion**. Its
[installation guide][qm-1515-companion] requires detached native-USB flashing, explicit first-install
erase confirmation, a verified backup when existing settings must remain recoverable, and separate
host GPIO preparation. Scout's USB remains empty while seated. The legacy USB and FLOW2 choices
retain their own profiles; installing the app does not convert an existing setup.

This follow-up updates installation pointers only. It preserves the original source pins, firmware
digest, acceptance JSON and physical results within their historical scope. Use the current guide's
acceptance limits: a successful local C5 connection or role change does not establish second-node
wireless relay or sustained cluster throughput.

[scout-041]: https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.4.1
[qm-1515-companion]: https://github.com/valleytechsolutions/Quartermaster/blob/v1.5.15/docs/Scout-Companion.md#choose-the-matching-firmware
[qm-1512]: https://github.com/valleytechsolutions/Quartermaster/tree/b3b2401e3bda57508e4022dd68521a99bdb54746
[qm-1512-channels]: https://github.com/valleytechsolutions/Quartermaster/blob/b3b2401e3bda57508e4022dd68521a99bdb54746/docs/guide/channel-priority.md
[qm-1512-companion]: https://github.com/valleytechsolutions/Quartermaster/blob/b3b2401e3bda57508e4022dd68521a99bdb54746/docs/Scout-Companion.md
[companion-contribution]: https://github.com/pingequalab/esp32-c5-companion/pull/1
[companion-wiring]: https://github.com/valleytechsolutions/esp32-c5-companion/blob/af0d04dd3cca32fa20ee80dd20b888b99c6f5349/docs/WIRING.md
[upstream-source]: https://github.com/pingequalab/scout-cap-firmware/tree/a75decfa40c0460175905d20198c7ed635d31fea
[upstream-home]: https://github.com/pingequalab/scout-cap-firmware
[upstream-license]: https://github.com/pingequalab/scout-cap-firmware/blob/a75decfa40c0460175905d20198c7ed635d31fea/LICENSE
[companion-source]: https://github.com/pingequalab/esp32-c5-companion/tree/c09a279284af36f067e3c6e422f6c4f0a7e4eba6
[companion-qm]: https://github.com/pingequalab/esp32-c5-companion/blob/c09a279284af36f067e3c6e422f6c4f0a7e4eba6/src/protocols/proto_qm.cpp
[companion-board]: https://github.com/pingequalab/esp32-c5-companion/blob/c09a279284af36f067e3c6e422f6c4f0a7e4eba6/boards/cardputer-adv-ext-cap-scoutcap.json
[companion-spec]: https://github.com/pingequalab/esp32-c5-companion/blob/c09a279284af36f067e3c6e422f6c4f0a7e4eba6/docs/SPEC.md
[product]: https://www.pingequa.com/products/cardputer-adv-scout-cap
[factory-flasher]: https://flash.pingequa.com/devices/scout-cap
[m5]: https://docs.m5stack.com/en/CardputerZero
[rpi-uart]: https://github.com/raspberrypi/linux/blob/2ce6281c8e148e1b42e9eafa5826a3b5b8afc557/drivers/tty/serial/rpi-fw-uart.c
[qm-baseline]: https://github.com/valleytechsolutions/Quartermaster/tree/0bde4b292c0a97ebe2ac9ead6d8d2b1068f81592
[qm-source]: https://github.com/valleytechsolutions/Quartermaster/tree/fec76059787eee75f033240bd8ce8a950d695b43
[qm-acceptance]: https://github.com/valleytechsolutions/Quartermaster/blob/9521950719d1d30d9e9064efa67609badc63879d/docs/Scout-GPIO-Flow.md
[qm-public-protocol]: https://github.com/valleytechsolutions/Quartermaster/blob/0bde4b292c0a97ebe2ac9ead6d8d2b1068f81592/docs/Scout-GPIO-Protocol.md
[qm-scout-guide]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/docs/Scout-Cap.md
[qm-flow]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/docs/Scout-GPIO-Flow.md
[qm-gpio]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/scout_gpio.py
[qm-managed]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/scout_managed.py
[qm-profile]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/scout_profile.py
[qm-poll]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/scout_poll.py
[qm-port]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/scout_port.py
[qm-nodes]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/nodes/esp32.py
[qm-status-ui]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/ui/scout_link.py
[qm-setup]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/tools/scout_gpio_setup.py
[qm-trial]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/tools/scout_gpio_trial.py
[qm-setup-manifest]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/tools/scout_gpio_trial/manifest.json
[qm-reservation]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/tools/scout_gpio_trial/scout-header-reserve.dts
[qm-manifest]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/quartermaster/assets/node/scout/gpio/quartermaster-node.json
[qm-uart]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_gpio_uart.c
[qm-wire]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_flow/wire.cpp
[qm-engine]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_flow/engine.cpp
[qm-wrapper]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_flow/scout_poll_v2.cpp
[qm-codec]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_flow/compact.cpp
[qm-backlog]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/scout_backlog.c
[qm-uplink]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/main/uplink.c
[qm-recovery-tests]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/tests/test_scout_recovery.py
[qm-contributing]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/CONTRIBUTING.md
[qm-build]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/build-scout-gpio-flow.sh
[qm-build-reference]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/firmware/quartermaster-node/reference/README.md
[qm-license]: https://github.com/valleytechsolutions/Quartermaster/blob/fec76059787eee75f033240bd8ce8a950d695b43/LICENSE
