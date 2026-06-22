# Makefile для PlantsMonitor (ESP32)
# Требуется arduino-cli: https://arduino.github.io/arduino-cli/
#
# Быстрый старт:
#   make deps          # один раз: поставить ядро ESP32
#   make secrets       # создать secrets.h из шаблона (если ещё нет)
#   make ports         # посмотреть доступные COM-порты
#   make flash PORT=COM5
#   make monitor PORT=COM5
#   make go PORT=COM5  # прошить и сразу открыть serial
#
# Переменные можно переопределять: make flash PORT=COM7 BAUD=115200

SKETCH := PlantsMonitor
FQBN   ?= esp32:esp32:esp32
PORT   ?= COM3
BAUD   ?= 115200
CLI    ?= arduino-cli

# OTA (прошивка по Wi-Fi)
OTA_IP   ?= 192.168.88.57
OTA_PASS ?= plants-ota

ESP32_URL := https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json

.PHONY: help deps secrets compile flash upload monitor go ports clean

help:
	@echo "Цели:"
	@echo "  make deps              - установить ядро ESP32 (один раз)"
	@echo "  make secrets           - создать secrets.h из шаблона"
	@echo "  make ports             - список COM-портов"
	@echo "  make compile           - только собрать"
	@echo "  make flash PORT=COMx   - собрать и прошить по USB"
	@echo "  make ota OTA_IP=x.x.x.x - прошить по Wi-Fi (OTA)"
	@echo "  make monitor PORT=COMx - открыть serial-монитор ($(BAUD) бод)"
	@echo "  make go PORT=COMx      - прошить по USB и сразу открыть serial"
	@echo "  make clean             - удалить артефакты сборки"

# Установка тулчейна ESP32 (выполнить один раз)
deps:
	$(CLI) config init --overwrite
	$(CLI) config add board_manager.additional_urls $(ESP32_URL)
	$(CLI) core update-index
	$(CLI) core install esp32:esp32

# Создать secrets.h из примера, если его ещё нет
secrets:
	@if [ ! -f $(SKETCH)/secrets.h ]; then \
		cp $(SKETCH)/secrets.example.h $(SKETCH)/secrets.h; \
		echo "Создан $(SKETCH)/secrets.h — впишите туда свой Wi-Fi"; \
	else \
		echo "$(SKETCH)/secrets.h уже существует"; \
	fi

ports:
	$(CLI) board list

compile:
	$(CLI) compile --fqbn $(FQBN) $(SKETCH)

flash upload: compile
	$(CLI) upload -p $(PORT) --fqbn $(FQBN) $(SKETCH)

monitor:
	$(CLI) monitor -p $(PORT) -c baudrate=$(BAUD)

# Прошить по Wi-Fi (OTA). Плата уже должна работать с OTA-прошивкой.
#   make ota                         # на адрес по умолчанию
#   make ota OTA_IP=192.168.88.57    # на другой адрес
ota: compile
	$(CLI) upload -p $(OTA_IP) --fqbn $(FQBN) --upload-field password=$(OTA_PASS) $(SKETCH)

# Прошить по USB и сразу открыть serial-монитор
go: flash monitor

clean:
	rm -rf $(SKETCH)/build
