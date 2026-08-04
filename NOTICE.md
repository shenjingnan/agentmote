# Notices and Disclaimers

## Compatibility implementation

AgentMote is an independent, unofficial compatibility project. It is not
affiliated with, authorized by, endorsed by, sponsored by, or supported by
OpenAI or Work Louder.

The Codex Micro compatible BLE HID behavior in this project was independently
implemented with reference to the MIT-licensed `codex-micro-4-core2` project,
Copyright (c) 2026 imliubo.

OpenAI, ChatGPT, and Codex are trademarks or registered trademarks of OpenAI.
Work Louder and Codex Micro product branding belong to their respective owners.
Names and marks are used only to identify compatibility.

## Protocol and security

This firmware implements an undocumented vendor HID interface. Device names,
identifiers, report formats, key identifiers, and RPC method names may change
without notice and are not stable public APIs.

BLE pairing uses Just Works bonding without passkey authentication. Use the
device only in a trusted environment. The firmware sends control events to the
paired host. It does not capture, process, or transmit microphone audio.

See LICENSE for warranty and liability terms.
