CC = gcc
CXX = g++

OUTPUT := dinput8.dll
OUTPUT_COPY ?=

OBJS=main.o game.o rdbemu.o mattex_bridge.o layer2.o extra_overlay.o camera_tool.o physics_uncensor.o ui.o misc.o debug_enc.o debug.o
OBJS += imgui/imgui.o imgui/imgui_draw.o imgui/imgui_tables.o imgui/imgui_widgets.o imgui/imgui_impl_win32.o imgui/imgui_impl_dx12.o
OBJS += ../eternity_common/crypto/sha1.o ../eternity_common/crypto/md5.o ../eternity_common/crypto/rijndael.o
OBJS += ../eternity_common/UtilsMisc.o ../eternity_common/UtilsFS.o ../eternity_common/UtilsStr.o ../eternity_common/UtilsZlib.o ../eternity_common/UtilsCrypto.o ../eternity_common/UtilsXML.o ../eternity_common/BaseFile.o  
OBJS += ../eternity_common/Stream.o ../eternity_common/MemoryStream.o ../eternity_common/FixedMemoryStream.o ../eternity_common/FileStream.o
OBJS += ../eternity_common/IniFile.o
OBJS += ../eternity_common/DOA6/RdbFile.o ../eternity_common/DOA6/RnkFile.o
OBJS += ../eternity_common/PatchUtils.o ../eternity_common/EPatchFile.o
OBJS += ../eternity_common/tinyxml/tinyxml.o ../eternity_common/tinyxml/tinystr.o ../eternity_common/tinyxml/tinyxmlerror.o ../eternity_common/tinyxml/tinyxmlparser.o
DEPS := $(OBJS:.o=.d)
CFLAGS +=-Wall -I. -I../eternity_common -MMD -MP -std=gnu99 -mms-bitfields -s -Os -ffunction-sections -fno-ident -masm=intel
CFLAGS += -static -static-libgcc -static-libstdc++
CXXFLAGS +=-Wall -Wno-strict-aliasing -I. -Iimgui -I../eternity_common -MMD -MP -Os -ffunction-sections -fno-ident -std=c++11 -mms-bitfields -DTIXML_USE_STL -DDEV_BUILD -DIMGUI_DISABLE_DEMO_WINDOWS -DIMGUI_DISABLE_DEBUG_TOOLS
CXXFLAGS += -static-libgcc -static-libstdc++ -static
LDFLAGS=-L. -shared -static -static-libgcc -static-libstdc++ -s -Wl,--gc-sections,--subsystem,windows,--kill-at,--enable-stdcall-fixup
LIBS = -Wl,-Bstatic -lstdc++ -lminhook -lz -lwinpthread -Wl,-Bdynamic -lgdi32 -ld3d12 -ldxgi -ld3dcompiler_47 -ldwmapi -lversion -lpsapi -lwininet -ldbghelp -lole32 -luuid

all: $(OUTPUT)
	@if [ -n "$(OUTPUT_COPY)" ] && [ -d "$$(dirname "$(OUTPUT_COPY)")" ]; then cp -f $(OUTPUT) "$(OUTPUT_COPY)"; fi

clean:
	rm -f $(OUTPUT) *.o *.d
	rm -f imgui/*.o imgui/*.d
	rm -f ../eternity_common/*.o ../eternity_common/*.d
	rm -f ../eternity_common/tinyxml/*.o ../eternity_common/tinyxml/*.d
	rm -f ../eternity_common/crypto/*.o ../eternity_common/crypto/*.d
	rm -f ../eternity_common/DOA6/*.o ../eternity_common/DOA6/*.d

imgui/%.o: imgui/%.cpp
	$(CXX) -Os -ffunction-sections -fno-ident -std=c++11 -mms-bitfields -Iimgui -DIMGUI_IMPL_WIN32_DISABLE_GAMEPAD -DIMGUI_DISABLE_DEMO_WINDOWS -DIMGUI_DISABLE_DEBUG_TOOLS -MMD -MP -Wall -Wno-strict-aliasing -Wno-array-bounds -c -o $@ $<

mattex_bridge.o: mattex_bridge.cpp mattex_bridge.h ../dok_patcher.hpp ../color_mask.hpp ../third_party/bcdec.h ../third_party/bc_enc.hpp ../katana_types.hpp ../z_inflate.hpp
	$(CXX) -Wall -I.. -I../eternity_common -MMD -MP -O2 -ffunction-sections -fno-ident -std=c++20 -mms-bitfields -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -c -o $@ $<

$(OUTPUT): $(OBJS) dinput8_lr.def
	$(LINK.c) $(LDFLAGS) -o $@ $(OBJS) dinput8_lr.def $(LIBS)

-include $(DEPS)
