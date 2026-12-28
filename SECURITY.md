# Security Policy

## Supported Versions

Security fixes are applied to the latest `main` branch and the most recent tagged release.

## Reporting a Vulnerability

If you discover a security issue in PinPix (for example, arbitrary file overwrite, unsafe local socket / IPC handling, ONNX model download verification bypass, or unintended pixel/screen leakage during capture or recording), please report it privately rather than opening a public issue:

- Use GitHub's **Security Advisories** ("Report a vulnerability") on [EPower233/PinPix](https://github.com/EPower233/PinPix/security/advisories/new).

Please include:
- A concise description of the issue and its security impact
- Steps to reproduce (including distro, Wayland compositor or X11 WM, and `pinpix --doctor` output if relevant)
- Any suggested fix or mitigation

We will acknowledge reports promptly and coordinate a fix before public disclosure.
