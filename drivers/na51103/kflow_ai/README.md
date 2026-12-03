# kflow_ai: not replaced

The vendor's `hdal/kflow_ai/kflow_ai.ko` (Novatek's neural-network engines, CNN /
NUE / NUE2 at `ai@f0420000`) has no open replacement and no stub. The
engines run link lists produced by Novatek's closed model compiler and
patched by binary-only kernel code; the SDKs carry only the Linux ioctl
glue as source, and the user-space ABI differs between the two boards'
builds. `App` has its own error path for a missing `/dev/kflow_ai_net`.
Details, the hardware that is known, and what a replacement would need:
[docs/ai.md](../docs/ai.md).

Leave `kflow_ai.ko` out of the load script; its `insmod` failing does
not stop the vendor scripts.
