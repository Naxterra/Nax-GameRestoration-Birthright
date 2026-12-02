# Must never happen

This list is a draft and is waiting for the owner's approval.

- The preparation and linking tools must never modify, move, or delete the user's original CD image, patch installer, or prepared `WINBR.EXE`.
- The repository and any release must never contain original game code, graphics, sound, text, save files, or linked `BirthrightEngine.exe` binaries derived from the game.
- The PE linker and the Direct3D 12 bridge must never enable address-specific input or timing hooks on an unrecognized executable; both must verify the expected SHA-256 fingerprint first.
- Preparation must never run the supplied game or patch installers and must never publish a half-prepared game folder into a non-empty destination.
- Screenshot and settings writes must never leave half-written files behind; PNG screenshots write to a temporary file first and replace the target atomically.
- Uninstalling must never leave application binaries, shortcuts, or registry entries behind, apart from user game data and saves kept by choice.
