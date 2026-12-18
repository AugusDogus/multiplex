# Xbox One (1080p60) & Xbox One X (4K60 HDR10)

## Retail Dev Mode (Official, Zero Exploit)

- Covers **both** Xbox One (`Durango`, 1080p60 SDR, 5 GiB app budget) and Xbox One X (`Scorpio`, 4K60 HDR10, 9 GiB app budget) from one unified C11 UWP/GDK DX12 binary with runtime hardware model detection (`mpx_xbox_one_detect_model()`).
- Uses DirectX 12 GPU-quad submission and Windows `MediaFoundation` + D3D11VA hardware video decoding (H.264, HEVC Main10 4K60 HDR10).
- Deploy directly over LAN via `scripts/deploy-xbox-device-portal.sh` (`https://<XBOX_IP>:11443`).

## Optional Rune `wgpu` DX12 Path

- Because Xbox One / One X Retail Dev Mode supports Win32/UWP DirectX 12 natively, teams targeting only modern Xbox hardware can alternatively compile the Rust Rune desktop client (`crates/mpx-core-rs` + `wgpu` DX12 backend) directly for UWP/GDK x86_64 while keeping 100% token and SyncPlay v1.6.4 parity with `packages/mpx-core`.
