# Unwired host-only identity core (paused; optional UFS evidence tool)

No DXE entry, INF, plugin registration, BootServices adapter, GOP or candidate.
This directory is **not enabled** and does not define a new firmware protocol ABI.
The UFS component work is the main line; this optional identity tool is paused.

IdentityCore.c copies individual public BlockIo fields through injected mock
readers. It allocates fixed workspace before an ordinary memory map, allows only
known firmware RAM descriptors, checks full ranges/overflow, bounds paths to
16KiB/128 nodes and handles to64, and compares descriptions/pointers/fields/path
bytes before/after. Failures mark incomplete, no automatic recapture/TPL/IRQ
changes. Map inclusion **does not** prove object size or lifetime: normal installed
providers and no concurrent uninstall/unload remain assumptions, not a sandbox.

HostTest.c has13 synthetic scenarios; the host binary uses ASan/UBSan with
`-fno-sanitize-recover=all`. QrHost.c only adapts the unmodified public
MsGraphicsPkg QrEncoderLib for host guard/cleanup checks. Its geometry/initial
allocation/Blt-error mock coverage is not exhaustive QR-internal OOM proof.
No pixel decode or actual GOP/font/menu validation ran. Host file output exists
only in test adapters to save ignored synthetic fixtures, never firmware logs.

Compile the core on WSL with clang, C11, `-fshort-wchar -DMDEPKG_NDEBUG`,
`-Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all`,
include the pinned Mu_Basecore MdePkg/Include and Include/X64, and link
IdentityCore.c + HostTest.c to ignored device `.cache/ufs-identity-core/host-test`.
Run with a path in that cache for a synthetic JSON fixture. Exact executed
commands and statuses are in device `.cache/ufs-identity-core/selfcheck.json`.
This is a host executable, not firmware build or vendor-code execution.

Known historical volume/power/Tools/QR input is reusable, not a new gate.
Explicit host page events are UP/DOWN and SCAN_SUSPEND/Enter/Esc exit, no old
logger speed control/rotation and no continue-XNU button. Actual input adapter
and candidate configuration are not implemented. Do not change ConnectAll or
assume timeout<0 universally disables automatic selection. Passive plugin design
would not imply zero boot I/O. No collection/UEFI/storage method is authorized
by these host tests, and no menu candidate is to be generated from this directory.
