<!--
SPDX-FileCopyrightText: 2017-2026 Dyne.org foundation

SPDX-License-Identifier: AGPL-3.0-or-later
-->

<div align="center">

# Zenroom crypto VM <!-- omit in toc -->

## A small, portable cryptographic virtual machine <!-- omit in toc -->

<a href="https://zenroom.org">
  <img src="docs/_media/images/zenroom_logotype.png" width="1000" alt="Zenroom">
</a>
</div>
<br><br>

Zenroom brings **crypto agility** to existing software. Embed the virtual
machine in your application and write your cryptographic procedures in
**Zencode**, a language you can read almost like English.

A Zencode contract says what data you have, what you want to do with it
and what to return. The very same text you read and review runs on a phone,
in a web browser or on a server.

We've been developing Zenroom at [Dyne.org](https://dyne.org) since 2017.
Now in its fifth stable release series, Zenroom is part of projects as
diverse as the [DIDROOM](https://didroom.com) digital identity wallet
and [Zexec](https://github.com/dyne/zexec), which runs signed commands
on remote machines.

## 🔑 Crypto agility

Suppose your application signs documents with Ed25519. You want to start
signing new documents with a post-quantum algorithm. What happens to all
the documents you signed yesterday?

With Zenroom you can keep the contract that verifies the old signatures
and write a new one for ML-DSA-44. Your application calls `zencode_exec`
in both cases. You can review, test and version the contracts separately
and share them across applications.

You'll need a new key pair. You'll also want to agree with your partners
on which signatures to accept and from what date. The code that calls
Zenroom can stay the same.

If you only need a signature, the [C API](src/zenroom.h) and
[JavaScript bindings](bindings/javascript/) also let you select Ed25519,
ECDSA on P-256 or ML-DSA-44 by name. For more elaborate contracts, Zencode
can combine signatures with encryption, zero-knowledge proofs and selective
disclosure of credentials. You can also program the VM in Lua.

---

<div id="toc">

### 🚩 Table of contents <!-- omit in toc -->

- [🔑 Crypto agility](#-crypto-agility)
- [🎮 Quick start](#-quick-start)
- [💾 Build](#-build)
- [🧩 Projects using Zenroom](#-projects-using-zenroom)
- [⌛ Timeline](#-timeline)
- [👤 Contributing](#-contributing)
- [💼 License](#-license)
- [🗞️ More information](#️-more-information)

</div>

---
## 🎮 Quick start

Let's sign a message. Copy this contract into the Zencode tab in
[ApiRoom](https://apiroom.net) and press **Play**, or save it as `sign.zen`
and run `./zenroom -z sign.zen`.

```gherkin
Scenario eddsa
Given I am known as 'Alice'
When I create the eddsa key
and I create the eddsa public key
and I write string 'Ciao' in 'message'
and I create the eddsa signature of 'message'
Then print the 'message' as 'string'
and print the 'eddsa public key'
and print the 'eddsa signature'
```

Zenroom prints a JSON object with the message, Alice's public key and her
signature. The secret key stays in the VM. This example creates a fresh
key pair each time you run it.

Try changing the first line to `Scenario qp` and replacing `eddsa` with
`mldsa44` in the rest of the contract. Compare the sizes of the two public
keys and signatures. For examples that use a keyring and verify the
signature, see the [EdDSA](test/zencode/generic_eddsa.bats) and
[ML-DSA-44](test/zencode/generic_mldsa44.bats) tests.

<div align=center>
<img src="docs/_media/images/apiroom/apiroomExampleREADME.png" width=80% alt="The ApiRoom editor">
</div>

Read the [Zencode cookbook](https://dev.zenroom.org/#/pages/zencode-cookbook-intro)
or follow the [embedding guide](https://dev.zenroom.org/#/pages/how-to-embed)
to call Zenroom from your application. You'll find [language bindings](bindings/)
for JavaScript, Python, Go, Rust and more.

**[🔝 back to top](#toc)**

---
## 💾 Build

On GNU/Linux you'll need Git, GNU Make, CMake, GCC and G++ with C++20
support, the Readline development headers, curl and xxd.

```sh
make linux-exe
./zenroom -z sign.zen
```

To embed Zenroom as a shared library, run `make linux-lib`. This builds
`libzenroom.so`. The public interface is in [zenroom.h](src/zenroom.h).

Run `make` to list all targets. Use [Emscripten](https://emscripten.org/)
and Yarn for `make node-wasm`, or [Dyne's musl toolchain](https://github.com/dyne/musl/)
for `make musl`. See [Building from source](https://dev.zenroom.org/#/pages/how-to-build)
for other platforms.

**[🔝 back to top](#toc)**

---
## 🧩 Projects using Zenroom

Here are some of the projects built with Zenroom and Zencode.

- [CREDIMI: EUDI-ARF wallet certification](https://credimi.io)
- [DIDROOM: EUDI and W3C VC wallet, verifier and issuer dashboard](https://didroom.com)
- [W3C compatible Distributed Identity did:dyne](https://did.dyne.org)
- [Global Passport Project](https://globalpassportproject.org)
- [Keypairoom mnemonic deterministic and private keypairs](https://github.com/LedgerProject/keypairoom)
- [Simple Android app to show how to use Zenroom libs](https://github.com/dyne/Zenroom-Android-app)
- [Zexec safe remote execution of signed commands](https://github.com/dyne/zexec)
- [Micro-service to produce ECDSA signed unix timestamps](https://github.com/dyne/zenstamp)
- [Sawroom Transaction Processor for Hyperledger Sawtooth](https://github.com/dyne/sawroom)
- [RedRoom Crypto module for Redis](https://github.com/dyne/redroom)
- [Lotionroom Tendermint / Cosmos proof of concept with Zenroom](https://github.com/dyne/lotionroom)
- [ZenSchnorr API for Schnorr signatures](https://github.com/wires/zenschnorr)
- [Great Dane DNSSEC as a AV store for Zenroom](https://github.com/dyne/great-dane)
- [Zen-Web-Ext Web extensions encapsulating Zenroom functionality](https://github.com/LedgerProject/zen-web-ext)
- [Planetmint by the IPDB foundation](https://ipdb.io)

**[🔝 back to top](#toc)**

---
## ⌛ Timeline

- 2017 - Proof of Concept
- 2018 - Prototype and Alpha release series
- 2019 - Stable release series `v1` (now EOL)
- 2022 - Stable release series [v2](https://github.com/dyne/Zenroom/tree/v2) until LTS `v2.22.1`
- 2023 - Stable release series [v3](https://github.com/dyne/Zenroom/tree/v3) until LTS `v3.23.4`
- 2023–2024 - Stable release series [v4](https://github.com/dyne/Zenroom/tree/v4) until LTS `v4.47.0`
- 2025 - Start of the [v5 release series](https://github.com/dyne/Zenroom/releases/tag/v5.0.0)

See the [releases](https://github.com/dyne/Zenroom/releases) for downloads and changes.

**[🔝 back to top](#toc)**

---
## 👤 Contributing

[Fork Zenroom](../../fork), make your changes on a branch and send us a
pull request. A small contract or a test that shows what changed helps us
review your contribution. See [AGENTS.md](AGENTS.md) for a guide to the
source and instructions for running the tests. Thank you!

**[🔝 back to top](#toc)**

---
## 💼 License

Copyright (C) 2017-2026 Dyne.org foundation

Designed and written by Denis "[Jaromil](https://jaromil.dyne.org)"
Roio with the help of [Puria](https://github.com/puria) Nafisi Azizi
and [Andrea](https://www.linkedin.com/in/andrea-d-intino/) D'Intino.

Includes code contributions by Alberto Lerda, Matteo Cristino, Danilo
Spinella, Luca Di Domenico, Rebecca Selvaggini, Filippo Trotter, Nicola Suzzi, Giulio Sacchet.

Reviews and suggestions contributed by: Richard Stallman, Daniele
Lacamera, Enrico Zimuel, Sofía Celi, Sebastian Blichfeld, Adam Burns,
Thomas Fuerstner, Jürgen Eckel, Massimo Romano

Zenroom [complies with the REUSE license specification](https://api.reuse.software/info/github.com/dyne/zenroom) and redistributes:
- Lua 5.4 - Copyright © 1994–2025 Lua.org, PUC-Rio.
- Apache Milagro Crypto Library (AMCL)
- Various Lua libraries released under Apache/MIT/CC0 license

Special thanks to our colleagues in the [DECODE
project](https://decodeproject.eu) whose research has inspired the
birth of this project: Francesca Bria, George Danezis, Ola Bini, Mark
de Villiers, Ivan Jelincic, Alberto Sonnino, Jim Barritt, Christian
Espinoza, Samuel Mulube and Nina Boelsums.

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as
published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Affero General Public License for more details.

You should have received a copy of the GNU Affero General Public
License along with this program.  If not, see
<https://www.gnu.org/licenses/>.


**[🔝 back to top](#toc)**

---
## 🗞️ More information

* Product website: http://zenroom.org/
* Zenroom developer website: https://dev.zenroom.org/
* Zencode whitepaper: https://files.dyne.org/zenroom/Zencode_Whitepaper.pdf
* Tutorials:
  * [Bitcoin secure off-line wallet](https://news.dyne.org/bitcoin-secure-off-line-wallet/)
  * [Easy Ethereum (and ERC20) transactions](https://news.dyne.org/easy-ethereum-transactions-with-zenroom/)
  * [Quantum Proof Crypto](https://news.dyne.org/quantum-proof-cryptography-made-easy-with-zenroom/)

**[🔝 back to top](#toc)**

---

<p align="center">
  <a href="https://dyne.org">
    <img src="https://dyne.org/favicon.svg" width="170">
  </a>
</p>
