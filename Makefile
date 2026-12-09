# Host-native emulator loop (see docs/emulator.md).
EMU   := build/emu

.PHONY: emu emu-build
emu-build:
	cmake -S tools/emu -B $(EMU) >/dev/null && cmake --build $(EMU) -j8

emu: emu-build
	tools/emu/run.sh
