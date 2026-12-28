# Changelog

Notable changes to Pontella, following [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and [Semantic Versioning](https://semver.org/). While it is at 0.x, a new minor version may not connect to older ones: update both computers.

## [Unreleased]

## [0.2.1] - 2026-12-28

### Fixed

- The Ubuntu 26.04 package can use another computer's monitors on KDE Plasma. In 0.2.0 it could only lend.

## [0.2.0] - 2026-12-28

Protocol 2: it does not connect to 0.1.0.

### Added

- Copy whole folders, with everything inside them.
- Transfer progress, with a cancel button on both computers and a system notification when a long one is ready to paste.
- A clipboard switch, next to the mouse and keyboard ones. It works in both directions.

### Changed

- Files of any size: they are written to disk as they arrive. The 100 MB limit is gone.
- Anything over 100 MB or 1000 items waits until you press "Send".
- What you turn off stays off when a dropped connection comes back.

## [0.1.0] - 2026-12-28

First version of the app for any mix of Windows, Ubuntu and KDE.

### Added

- Borrow or lend monitors, keyboard and mouse. Extend, mirror, or both.
- Sound, microphone, camera and clipboard. The camera and the microphone are only on while something uses them.
- Pairing with a six-digit code, over TLS 1.3.
- Whoever is at the controlled computer comes first, and can turn off the other's mouse or keyboard.
- Installers for Windows, Ubuntu and Arch. English and Spanish.

[Unreleased]: https://github.com/paell0/pontella/compare/v0.2.1...HEAD
[0.2.1]: https://github.com/paell0/pontella/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/paell0/pontella/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/paell0/pontella/releases/tag/v0.1.0
