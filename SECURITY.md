# Security & Code Signing Policy / 安全与代码签名说明

## Official Code Signing Certificate / 官方代码签名证书

All official OpenWsa `v2.3.0` Windows host binaries (`WsaClient.exe`, `OpenWsaDeviceHost.exe`, `OpenWsaMediaProxy.exe`, `WsaService.exe`, `OpenWsaSettings.exe`, `OpenWsaRecovery.exe`, `gfxstream_backend.dll`, `WsaProxy.dll`) are Authenticode-signed and RFC3161-timestamped:

- **Subject**: `CN=OpenWsa`
- **Algorithm**: RSA-4096 / SHA-256
- **SHA-1 Thumbprint**: `BA9CDD33F937F4DC41C05C72512557AAD21499E6`
- **Valid Until**: `2031-11-29`
- **Timestamp Authority**: DigiCert SHA256 RSA4096 Timestamp Responder (RFC3161)

### Verifying Downloads / 校验下载文件

1. **Verify ZIP SHA-256** against `SHA256SUMS.txt` published in [GitHub Releases](https://github.com/Chanyouhi/OpenWsa/releases):
   ```powershell
   Get-FileHash .\OpenWSA-v2.3.0-GMS-x64.zip -Algorithm SHA256
   ```
2. **Verify Binary Signatures** after running `Run-Install.cmd`:
   ```powershell
   Get-AuthenticodeSignature .\OpenWsaSettings\OpenWsaSettings.exe | Format-List Status, SignerCertificate, TimeStamperCertificate
   ```
   Expected: `Status : Valid`, `SignerCertificate.Thumbprint : BA9CDD33F937F4DC41C05C72512557AAD21499E6`.

## Network Isolation by Default / 默认网络隔离

OpenWsa enables **Windows Filtering Platform (WFP) Firewall Isolation** by default (`Local network access = Off`):
- Android apps can access the public Internet.
- Unsolicited traffic between Android and the Windows host or LAN private ranges (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`) is blocked at the kernel level, except DNS (`:53`) and OpenWsa's internal SystemUI host bridge (`:58532`).
- Users who need LAN access can toggle **Advanced settings → Bridging & sharing → Local network access**.

## Reporting a Vulnerability / 漏洞报告

If you discover a security vulnerability in OpenWsa, please open a private security advisory on GitHub at:
https://github.com/Chanyouhi/OpenWsa/security/advisories/new
(or open an Issue if it is non-sensitive).
