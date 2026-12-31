PYTHON ?= python3
VENV := $(CURDIR)/.venv
PIO := $(VENV)/bin/pio
export PLATFORMIO_CORE_DIR := $(CURDIR)/.platformio

.PHONY: setup firmware test upload
setup:
	$(PYTHON) -m venv "$(VENV)"
	"$(VENV)/bin/python" -m pip install -r requirements.txt

firmware:
	"$(PIO)" run -e grid

test:
	@mkdir -p .build
	$(CXX) -O2 -std=c++17 -Wall -Wextra -Werror -I src tests/grid_engine.cpp src/grid/Engine.cpp -o .build/grid-engine-test
	.build/grid-engine-test
	$(CXX) -O2 -std=c++17 -Wall -Wextra -Werror -I src tests/grid_presets.cpp src/grid/Presets.cpp src/grid/Engine.cpp -o .build/grid-presets-test
	.build/grid-presets-test

upload:
	"$(PIO)" run -e grid -t upload
