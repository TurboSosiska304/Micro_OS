# Post-quantum: the plan after 3.0

The owner's decision (3 December 2026): **post-quantum comes right after 3.0.**
This file says what that means, so the work does not start from a guess.

## Where the tree stands

* TLS is **Mbed TLS 3.6.2** (`third_party/mbedtls`, in the tree, Apache-2.0).
* That version has **no ML-KEM** (no `mlkem`/`kyber` in its headers), so the
  hybrid key exchange of TLS 1.3 is not available today.
* Symmetric cryptography needs nothing: AES-256 with a 256-bit key keeps its
  128-bit security against Grover, and our links already use it where the
  server allows.

## What "post-quantum" means, in the order of value

| Level | What it protects | Size and cost | Needed for |
|---|---|---|---|
| **Hybrid key exchange** (X25519 + ML-KEM-768) | a recorded session cannot be decrypted later, even by a quantum computer | keys of 1-1.5 KiB, tens of microseconds | **the actual promise** |
| **PQ signatures** (ML-DSA) in certificates | the chain of trust | 3-8 KiB certificates, servers hardly support it | later, and only when the servers do |
| everything else | already fine | - | - |

## The three paths, cheapest first

1. **Upgrade Mbed TLS** to a release that carries ML-KEM (4.x has it; 3.6 does
   not). The library is vendored, so this is the vendored drop, the config and
   our TLS tests. **Days to weeks.**
2. **Port ML-KEM alone** (the PQ-Crystals reference, CC0, 2-3 thousand lines)
   with the NIST KAT vectors as its gate. **Weeks**, and clean to prove.
3. **Put the hybrid group into TLS.** This is the real work: Mbed TLS does not
   expose a pluggable key-exchange group, so its TLS code is patched (the
   licence allows it) or the version that does it is taken. **Weeks to months.**

The order to try: (1), and (2)+(3) only if (1) is not enough.

## The gate

One handshake against a server that offers `X25519MLKEM768` (Cloudflare
publishes a test endpoint), and the gate asserts **the negotiated group by
name** - a number in the log, not "it works". Then the same against the
project's own server once it is post-quantum.

## What must be true first

Post-quantum protects a network. Today the machine has **no radio** (the 8265
driver stops at bring-up step 5) and no wire on the laptop. So the order the
owner set is right: 3.0 (the radio, the ring, the desk) first, then this.

## The risk, named

An Mbed TLS upgrade touches every TLS path the tree has: `pkg`, HTTP over TLS,
MQTT over TLS, the tests of each. The gate of the upgrade is not "it compiles"
but the whole `x86-net-smoke` and the TLS tests green, and the handshake of the
project's own server still works.

## The order the owner set (5 December 2026)

> the moment the network exists, post-quantum is the next thing we port.

That means the work is **not** a release of its own waiting for 4.0: it lands in
the release right after the radio works, next to it if the lanes allow.

| Step | What | Gate |
|---|---|---|
1 | **A ML-KEM-768** in the tree (a permissive implementation: `mlkem-native` or PQClean, Apache-2.0/MIT, vendored with its digest) | host tests against the NIST vectors |
2 | **The group of TLS 1.3**: `X25519MLKEM768` (codepoint `0x11EC`), the hybrid that Chrome makes the default, wired into the Mbed TLS handshake next to `x25519` | a handshake with a server that offers the hybrid; the ServerHello names the group |
3 | **No regression**: a server without the hybrid still connects over `x25519` | the old handshake still works |
4 | **Measured cost**: the handshake of both paths, in ms, on the metal | a number, not a feeling |

If the vendored Mbed TLS cannot carry a group without a patch, the patch lives
beside the port (`third_party/mbedtls` is Apache-2.0; a patch is allowed and is
named in `docs/licensing.md`), and the gate proves the group is really
negotiated - not that the header compiles.
