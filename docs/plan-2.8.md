# 2.8 "Evening Bells": signals across the wire

* Levitan, *Evening Bells*, 1892 (`docs/release-names.md`).
* The machine answers, keeps time, and holds a conversation over the network.
  The bell is a signal: HTTP, MQTT, NTP, telnet, DHCP - each one a clear ring,
  not noise.
* 2.7 made programs files; 2.8 makes the network a service a person can rely on
  after a reboot.

## The one criterion

The release is done when this sentence is true and proven by a gate:

> after a reboot, with no manual step, the machine obtains its address, serves an
> HTTP request, answers a telnet session, and has the right wall clock.

The proof is a scripted boot over QEMU networking where the services come up from
the normal boot path, not from a hand-typed command after the prompt.

## Lanes

A lane is done when its gate is green. Network tests use the existing QEMU user
network and fake-service patterns; a gate that needs the real internet is not a
release gate.

### The services

| Lane | Work | Gate |
|---|---|---|
| **N1 HTTP server, real keep-alive** | HTTP/1.1 keep-alive, one | several requests on one |
| **N2 MQTT** | MQTT client/service: connect, publish. | fake broker receives publish and. |
| **N3 NTP and time zone** | Boot sets clock from NTP when. | after net-smoke boot clock. |
| **N4 Telnet, several sessions** | Telnet accepts several sessions up. | two sessions concurrent. |
| **N5 DHCP renew** | DHCP client renews before expiry and keeps. | fake DHCP grants short lease. |

### The edges

| Lane | Work | Gate |
|---|---|---|
| **E1 Boot path** | Criterion services start from normal. | net smoke boots and proves. |
| **E2 Limits and diagnosis** | Bounds on sessions, connections. | watchdog reports starved. |

## What is not in 2.8

* No TLS server on the board unless the size and port constraints are closed; x86
  TLS stays as it is unless a lane proves otherwise.
* No IPv6, no packet reassembly, no congestion window redesign.
* No WiFi association; 2.6 is the bring-up, association follows its own gate.
* No HTTP/2, no WebSocket, no browser.
* No remote update as a user feature; the update path is separate from the
  service criterion.

## The rules that cost us days

1. **One QEMU per machine.** Network smokes are sensitive to orphan QEMU and
   stale TAP/user-net state; kill the orphan, then run the gate.
2. **A gate that says "answered nothing" must bring a dump.** A network hang
   without a watchdog line is not evidence.
3. **Diagnostics are off by default.** Packet traces and verbose HTTP logs are
   behind a flag; the normal gate log stays readable.
4. **One source of truth per fact.** The service limit is a constant in code and
   a sentence in the doc, not three numbers in three files.
5. **No gate needs the real internet.** Fake servers and QEMU user-net make the
   test deterministic.
6. **A lane commits and pushes after every step.** Network bugs hide; small
   commits make them bisectable.
