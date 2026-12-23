CXX ?= clang++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -O2
PYTHON ?= python3
PORT ?= /dev/cu.usbmodem101
OTA_HOST ?= zectrix-weather.local

UI_SRCS := components/zectrix_ui/zectrix_ui.cc
UI_INCS := -Icomponents/zectrix_ui/include -Icomponents/zectrix_ui/generated -Icomponents/zectrix_protocol/include

.PHONY: assets sim test menuconfig build flash monitor ota clean

assets:
	$(PYTHON) tools/generate_assets.py

test:
	@mkdir -p sim/build
	$(CXX) $(CXXFLAGS) $(UI_INCS) -Imain sim/test_protocol.cc main/sleep_scheduler.cc $(UI_SRCS) -o sim/build/test_protocol
	./sim/build/test_protocol

sim:
	@mkdir -p sim/build sim/output
	$(CXX) $(CXXFLAGS) $(UI_INCS) sim/sim_main.cc $(UI_SRCS) -o sim/build/render_sim
	./sim/build/render_sim sim/output
	$(PYTHON) sim/to_png.py sim/output

menuconfig:
	@if [ ! -f sdkconfig ]; then idf.py set-target esp32s3; fi
	idf.py menuconfig

build:
	@if [ ! -f sdkconfig ]; then idf.py set-target esp32s3; fi
	idf.py build

flash:
	idf.py -p $(PORT) flash

monitor:
	idf.py -p $(PORT) monitor

ota:
	curl --fail --progress-bar -H "Expect:" --data-binary @build/zectrix_weather.bin http://$(OTA_HOST)/ota && echo ""

clean:
	rm -rf sim/build sim/output
