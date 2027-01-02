# SPDX-License-Identifier: GPL-3.0-or-later
#
# Host tests for the code that needs no hardware.
#
#   make -C test/host              build and run every test
#   make -C test/host test_ota_rules   run one
#
# test_ota_rules covers the update rules of nb_ota (versions, release
# file names, notes); test_pbkdf2 the admin password's hash in nb_web, over
# a reference HMAC-SHA256 (hmac_sha256_host.c) in place of PSA Crypto.
# test_zb_attr covers what nb_zigbee makes of ZCL frames: names, .zb drivers
# and MQTT messages. It needs cJSON, which a first tools/build.sh fetches.
# test_zb_radio runs the EZSP coordinator against a simulated radio
# (fake_ncp.c); `build/test_zb_radio -v` shows its log. test_zb_net adds
# simulated devices to it: joining, messages, commands and the map.
# test_zb_znp runs the ZNP coordinator against a simulated CC2652
# (fake_znp.c); `VERBOSE=1 build/test_zb_znp` shows its log.
# test_zb_tasmota reads what a Tasmota bridge says of its network and devices.
# test_zb_router has the radio strengthen another network, and come back;
# test_zb_walk draws the map of such a network.
# test_zb_xmodem uploads radio firmware to a simulated bootloader.
# test_zb_bsl does the same with a simulated CC2652P.
# test_rules covers the triggers of nb_rules against the Berry scripts they replace.
# test_radios covers which radios run together.
# test_led covers when the light for Wi-Fi is on.
# test_ring covers the ring that keeps the log and MQTT's messages; test_topics
# the values that are sent alone, and what a new name does to them.
# test_ha covers what Home Assistant is told of the devices, and what it asks of
# them; its messages are read by test/emulator/ha_entities.py as Home Assistant would.
# test_home covers what a device is in a smart home's app, by HomeKit or Matter.
# test_home_list covers what is shown there, and the numbers that never change.
# test_circuits covers lamps that a wall switch cuts off from power, with the
# code that tells Bluetooth lamps (nb_lamps.c).
# test_usage covers what a report of the usage statistics holds and when it goes
# out, and what kind of device the bridge takes one for.
# test_news covers when somebody who waits for news of the devices gets it.
# test_relay covers how a ZigRouter is asked to send what Zigbee didn't deliver:
# what is written, signed and read; test_relays the asking, over a network that
# loses things; test_ways that and the queue together, and test_cases the same
# where it once went wrong.
# test_near_names covers what another network's devices are called, as a repeater reads it.
# test_time covers time zones, when their offset changes, and the sun there.
# test_ble_adv covers what Bluetooth sensors say, and arbitrary bytes;
# test_lamp what goes to and from the LampSmart Pro lamps, test_yeelight to and
# from Yeelight's.
# test_mi_cloud covers how Xiaomi's cloud is asked for a sensor's key, against
# answers of another implementation.
# test_tasmota_convert covers what tools/tasmota_convert.py makes of a backup.
# test_pages covers what of GitHub's releases gets onto the website, and where.

CC ?= cc
ROOT := ../..
BUILD := build
# Address and undefined-behaviour checks; `make SANITIZE=` builds without.
SANITIZE ?= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
# The last ones ask for what newlib declares without being asked, such as strdup().
CFLAGS := -std=c11 -I. -Wall -Wextra -Werror -g -O1 $(SANITIZE) -D_GNU_SOURCE -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE

OTA_DIR := $(ROOT)/components/nb_ota/src
WEB_DIR := $(ROOT)/components/nb_web/src

THREAD := ../../components/nb_thread/src
ZB := $(ROOT)/components/nb_zigbee
CJSON := $(ROOT)/managed_components/espressif__cjson/cJSON

TESTS := test_ota_rules test_pbkdf2 test_tasmota test_zb_attr test_zb_xmodem test_rcp test_zb_bsl test_zb_radio test_zb_znp test_zb_tasmota test_zb_router test_zb_walk test_zb_net test_rules test_ble_adv test_ble_adv_plain test_mi_cloud test_lamp test_yeelight test_yeelamps test_radios test_time test_ring test_led test_topics test_ha test_home test_home_list test_circuits test_usage test_news test_relay test_relays test_twins test_ways test_cases test_near_names test_carry test_relays_carry test_ways_carry test_cases_carry
SCRIPTS := test_tasmota_convert test_pages

.PHONY: all clean $(TESTS) $(SCRIPTS)
all: $(TESTS) $(SCRIPTS)

$(SCRIPTS): %: %.py
	python3 -B $<

$(filter-out test_ha,$(TESTS)): %: $(BUILD)/%
	./$(BUILD)/$@

$(BUILD)/test_ota_rules: test_ota_rules.c $(OTA_DIR)/nb_ota_rules.c $(OTA_DIR)/nb_ota_rules.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(OTA_DIR) -o $@ test_ota_rules.c $(OTA_DIR)/nb_ota_rules.c -lm

$(BUILD)/test_pbkdf2: test_pbkdf2.c hmac_sha256_host.c $(WEB_DIR)/nb_web_pbkdf2.c $(WEB_DIR)/nb_web_pbkdf2.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(WEB_DIR) -o $@ test_pbkdf2.c hmac_sha256_host.c $(WEB_DIR)/nb_web_pbkdf2.c -lm

SET_DIR := $(ROOT)/components/nb_settings/src
$(BUILD)/test_tasmota: test_tasmota.c check.h $(SET_DIR)/nb_tasmota_text.c $(SET_DIR)/nb_tasmota_text.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(SET_DIR) -o $@ test_tasmota.c $(SET_DIR)/nb_tasmota_text.c -lm

ZB_ATTR := $(ZB)/src/zb_attr.c $(ZB)/src/zb_builtin.c $(ZB)/src/zb_driver.c $(ZB)/src/zb_ts0601.c $(ZB)/src/zb_zcl.c
# Not our code: its warnings aren't ours to fix.
$(BUILD)/cJSON.o: $(CJSON)/cJSON.c $(CJSON)/cJSON.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-error -w -c -o $@ $<

$(BUILD)/test_zb_attr: test_zb_attr.c check.h $(BUILD)/cJSON.o $(ZB_ATTR) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_zb_attr.c $(ZB_ATTR) $(BUILD)/cJSON.o -lm

ZB_RADIO := $(ZB)/src/zb_ezsp.c $(ZB)/src/zb_radio_ezsp.c $(ZB)/src/zb_util.c
$(BUILD)/test_zb_radio: test_zb_radio.c fake_ncp.c fake_ncp.h check.h $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -o $@ test_zb_radio.c fake_ncp.c $(ZB_RADIO) -lm

ZB_TAS := $(ZB)/src/zb_tasmota.c $(ZB)/src/zb_dev.c $(ZB_ATTR)
$(BUILD)/test_zb_tasmota: test_zb_tasmota.c nb_features.h odd.h check.h $(ZB_TAS) $(BUILD)/cJSON.o $(wildcard $(ZB)/include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(CJSON) -o $@ test_zb_tasmota.c $(ZB_TAS) $(BUILD)/cJSON.o -lm

ZB_ZNP := $(ZB)/src/zb_znp.c $(ZB)/src/zb_radio_znp.c $(ZB)/src/zb_util.c $(ZB_TAS)
$(BUILD)/test_zb_znp: test_zb_znp.c fake_znp.c fake_znp.h nb_features.h check.h $(BUILD)/cJSON.o $(ZB_ZNP) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_zb_znp.c fake_znp.c $(ZB_ZNP) $(BUILD)/cJSON.o -lm

$(BUILD)/test_zb_router: test_zb_router.c fake_ncp.c fake_ncp.h check.h $(ZB_RADIO) $(ZB)/src/zb_router.c $(ZB)/src/zb_walk.c $(ZB)/src/zb_zcl.c $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_zb_router.c fake_ncp.c $(ZB_RADIO) $(ZB)/src/zb_router.c $(ZB)/src/zb_walk.c $(ZB)/src/zb_zcl.c -lm

$(BUILD)/test_zb_walk: test_zb_walk.c nb_features.h check.h $(ZB)/src/zb_walk.c $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_zb_walk.c $(ZB)/src/zb_walk.c -lm

$(BUILD)/test_zb_xmodem: test_zb_xmodem.c fake_boot.c fake_boot.h check.h $(ZB)/src/zb_xmodem.c $(ZB)/include/zb_xmodem.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -o $@ test_zb_xmodem.c fake_boot.c $(ZB)/src/zb_xmodem.c -lm

$(BUILD)/test_rcp: test_rcp.c check.h $(THREAD)/rcp.c $(THREAD)/rcp.h $(ZB)/src/zb_util.c $(ZB)/include/zb_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(THREAD) -o $@ test_rcp.c $(THREAD)/rcp.c $(ZB)/src/zb_util.c -lm

$(BUILD)/test_zb_bsl: test_zb_bsl.c nb_features.h check.h $(ZB)/src/zb_bsl.c $(ZB)/src/zb_util.c $(ZB)/include/zb_bsl.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -o $@ test_zb_bsl.c $(ZB)/src/zb_bsl.c $(ZB)/src/zb_util.c -lm

ZB_NET := $(ZB)/src/zb_net.c $(ZB)/src/zb_interview.c $(ZB)/src/zb_tuya.c $(ZB)/src/zb_ts_dev.c $(ZB)/src/zb_ota.c $(ZB)/src/zb_reads.c $(ZB)/src/zb_map.c $(ZB)/src/zb_dev.c $(ZB)/src/zb_cmnd.c $(ZB)/src/zb_ties.c $(ZB)/src/zb_twins.c
$(BUILD)/test_zb_net: test_zb_net.c sim.c sim.h fake_ncp.c fake_ncp.h check.h $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_zb_net.c sim.c fake_ncp.c $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

RULES := $(ROOT)/components/nb_rules
$(BUILD)/test_rules: test_rules.c odd.h check.h $(BUILD)/cJSON.o $(wildcard $(RULES)/src/*.c $(RULES)/include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(RULES)/include -I$(CJSON) -o $@ test_rules.c $(wildcard $(RULES)/src/*.c) $(BUILD)/cJSON.o -lm

TOPICS := $(ZB_ATTR) $(ZB)/src/zb_dev.c $(ZB)/src/zb_util.c
BLE := $(ROOT)/components/nb_ble
BR_DIR := $(ROOT)/components/nb_bridge/src
$(BUILD)/test_news: test_news.c check.h esp_err.h $(WEB_DIR)/nb_web_news.c $(WEB_DIR)/nb_web_news.h $(ROOT)/components/nb_bridge/include/nb_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(ROOT)/components/nb_zigbee/include -I$(CJSON) -o $@ test_news.c $(WEB_DIR)/nb_web_news.c -lm

$(BUILD)/test_near_names: test_near_names.c check.h nb_features.h $(BR_DIR)/near_names.c $(BR_DIR)/near_names.h $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_near_names.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_relay: test_relay.c hmac_sha256_host.c odd.h check.h nb_features.h $(BR_DIR)/relay.c $(BR_DIR)/relay.h $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_relay.c hmac_sha256_host.c $(BR_DIR)/relay.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_carry: test_carry.c check.h nb_features.h hmac_sha256_host.c $(BR_DIR)/carry.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_carry.c hmac_sha256_host.c $(BR_DIR)/carry.c $(BR_DIR)/relay.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_relays: test_relays.c fake_lan.h fake_zr.c fake_zr.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_relays.c fake_zr.c hmac_sha256_host.c $(BR_DIR)/relay.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_relays_carry: test_relays.c fake_lan.h carry_zr.c $(BR_DIR)/carry.c fake_zr.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_relays.c carry_zr.c $(BR_DIR)/carry.c hmac_sha256_host.c $(BR_DIR)/relay.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_twins: test_twins.c check.h nb_features.h $(ZB)/src/zb_twins.c $(ZB)/src/zb_twins.h $(BUILD)/cJSON.o
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_twins.c $(ZB)/src/zb_twins.c $(BUILD)/cJSON.o -lm

$(BUILD)/test_ways: test_ways.c fake_lan.h fake_zr.c fake_zr.h sim.c sim.h fake_ncp.c fake_ncp.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_ways.c fake_zr.c sim.c fake_ncp.c hmac_sha256_host.c $(BR_DIR)/relay.c $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

$(BUILD)/test_cases: test_cases.c fake_zr.c fake_zr.h sim.c sim.h fake_ncp.c fake_ncp.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_cases.c fake_zr.c sim.c fake_ncp.c hmac_sha256_host.c $(BR_DIR)/relay.c $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

$(BUILD)/test_ways_carry: test_ways.c fake_lan.h carry_zr.c $(BR_DIR)/carry.c fake_zr.h sim.c sim.h fake_ncp.c fake_ncp.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_ways.c carry_zr.c $(BR_DIR)/carry.c sim.c fake_ncp.c hmac_sha256_host.c $(BR_DIR)/relay.c $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

$(BUILD)/test_cases_carry: test_cases.c carry_zr.c $(BR_DIR)/carry.c fake_zr.h sim.c sim.h fake_ncp.c fake_ncp.h hmac_sha256_host.c nb_fs.h nb_net.h check.h esp_err.h esp_log.h esp_random.h nb_features.h $(wildcard lwip/*.h psa/*.h) $(BR_DIR)/nb_relay.c $(BR_DIR)/relay.c $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DONE_ROUTER -I$(BR_DIR) -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_cases.c carry_zr.c $(BR_DIR)/carry.c sim.c fake_ncp.c hmac_sha256_host.c $(BR_DIR)/relay.c $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

$(BUILD)/test_radios: test_radios.c check.h $(BR_DIR)/nb_radios.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -o $@ test_radios.c -lm

NET_DIR := $(ROOT)/components/nb_net/src

LOG := $(ROOT)/components/nb_log
$(BUILD)/test_ring: test_ring.c check.h $(LOG)/src/nb_ring.c $(LOG)/include/nb_ring.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(LOG)/include -o $@ test_ring.c $(LOG)/src/nb_ring.c -lm

$(BUILD)/test_led: test_led.c check.h $(ROOT)/components/nb_led/include/nb_led.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ROOT)/components/nb_led/include -o $@ test_led.c -lm

$(BUILD)/test_topics: test_topics.c check.h esp_err.h nb_features.h $(BR_DIR)/nb_topics.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(ROOT)/components/nb_bridge/include -I$(ROOT)/components/nb_mqtt/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_topics.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_ha: test_ha.c check.h esp_err.h nb_features.h nb_net.h esp_app_desc.h $(BR_DIR)/nb_ha.c $(ZB)/src/zb_ha.c $(ZB)/src/zb_keys.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(ROOT)/components/nb_bridge/include -I$(ROOT)/components/nb_mqtt/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_ha.c $(ZB)/src/zb_ha.c $(ZB)/src/zb_keys.c $(TOPICS) $(BUILD)/cJSON.o -lm

test_ha: %: $(BUILD)/%
	./$(BUILD)/$@ --dump $(BUILD)/ha.txt
	python3 -B ../emulator/ha_entities.py $(BUILD)/ha.txt

$(BUILD)/test_home: test_home.c check.h nb_features.h $(ZB)/src/zb_home.c $(ZB)/src/zb_keys.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h ../fixtures/*.json)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_home.c $(ZB)/src/zb_home.c $(ZB)/src/zb_keys.c $(TOPICS) $(BUILD)/cJSON.o -lm

HOME_DIR := $(ROOT)/components/nb_home/src
$(BUILD)/test_home_list: test_home_list.c check.h odd.h $(HOME_DIR)/home_list.c $(HOME_DIR)/home_list.h $(BUILD)/cJSON.o
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(HOME_DIR) -I$(CJSON) -o $@ test_home_list.c $(HOME_DIR)/home_list.c $(BUILD)/cJSON.o -lm

$(BUILD)/test_circuits: test_circuits.c sim.c sim.h fake_ncp.c fake_ncp.h odd.h check.h esp_err.h nb_features.h esp_log.h esp_random.h $(wildcard freertos/*.h) $(BR_DIR)/nb_circuits.c $(BR_DIR)/nb_lamps.c $(BLE)/src/lamp_codec.c $(BUILD)/cJSON.o $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc $(BR_DIR)/*.h $(RULES)/src/*.c $(RULES)/include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BR_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(RULES)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_circuits.c sim.c fake_ncp.c $(BR_DIR)/nb_circuits.c $(BR_DIR)/nb_lamps.c $(BLE)/src/lamp_codec.c $(wildcard $(RULES)/src/*.c) $(ZB_NET) $(ZB_ATTR) $(ZB_RADIO) $(BUILD)/cJSON.o -lm

USAGE := $(ROOT)/components/nb_usage/src
$(BUILD)/test_usage: test_usage.c check.h $(USAGE)/nb_usage_report.c $(USAGE)/nb_usage_report.h $(SET_DIR)/nb_starts.c $(SET_DIR)/../include/nb_starts.h $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h ../fixtures/*.json ../fixtures/usage/*.json)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(USAGE) -I$(SET_DIR)/../include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_usage.c $(USAGE)/nb_usage_report.c $(SET_DIR)/nb_starts.c $(TOPICS) $(BUILD)/cJSON.o -lm

$(BUILD)/test_time: test_time.c check.h $(NET_DIR)/nb_net_rules.c $(NET_DIR)/nb_net_rules.h $(ROOT)/components/nb_rules/src/nb_sun.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(NET_DIR) -I$(ROOT)/components/nb_rules/include -I$(CJSON) -o $@ test_time.c $(NET_DIR)/nb_net_rules.c \
		$(ROOT)/components/nb_rules/src/nb_sun.c -lm

$(BUILD)/test_ble_adv: test_ble_adv.c aes_host.c check.h $(BLE)/src/ble_adv.c $(BLE)/include/ble_adv.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(BLE)/include -o $@ test_ble_adv.c aes_host.c $(BLE)/src/ble_adv.c -lm

# The same without USE_BLUETOOTH_KEYS, as a Bridge Pro has it.
$(BUILD)/test_ble_adv_plain: test_ble_adv.c check.h $(BLE)/src/ble_adv.c $(BLE)/include/ble_adv.h nb_features.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DWITHOUT_KEYS -I$(BLE)/include -o $@ test_ble_adv.c $(BLE)/src/ble_adv.c -lm

$(BUILD)/test_mi_cloud: test_mi_cloud.c hmac_sha256_host.c check.h $(ROOT)/components/nb_bridge/src/mi_cloud.c $(ROOT)/components/nb_bridge/src/mi_cloud.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-unused-function -I$(WEB_DIR) -I$(ROOT)/components/nb_bridge/src -o $@ test_mi_cloud.c $(ROOT)/components/nb_bridge/src/mi_cloud.c -lm

clean:
	$(RM) -r $(BUILD)

$(BUILD)/test_lamp: test_lamp.c check.h $(ROOT)/components/nb_ble/src/lamp_codec.c $(ROOT)/components/nb_ble/include/lamp_codec.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ROOT)/components/nb_ble/include -o $@ test_lamp.c $(ROOT)/components/nb_ble/src/lamp_codec.c -lm

$(BUILD)/test_yeelight: test_yeelight.c check.h $(ROOT)/components/nb_bridge/src/yeelight.c $(ROOT)/components/nb_bridge/src/yeelight.h $(BUILD)/cJSON.o
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(CJSON) -I$(ROOT)/components/nb_bridge/src -o $@ test_yeelight.c $(ROOT)/components/nb_bridge/src/yeelight.c $(BUILD)/cJSON.o -lm

$(BUILD)/test_yeelamps: test_yeelamps.c check.h esp_err.h esp_log.h nb_features.h $(wildcard lwip/*.h) $(BR_DIR)/nb_yeelight.c $(BR_DIR)/yeelight.c $(BUILD)/cJSON.o $(TOPICS) $(wildcard $(ZB)/include/*.h $(ZB)/src/*.h $(ZB)/src/*.inc $(BR_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DUSE_YEELIGHT -I$(BR_DIR) -I$(ROOT)/components/nb_bridge/include -I$(BLE)/include -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -o $@ test_yeelamps.c $(BR_DIR)/yeelight.c $(TOPICS) $(BUILD)/cJSON.o -lm

# Not a test: the devices for the emulator (test/emulator/).
.PHONY: fake_home
fake_home: $(BUILD)/fake_home
$(BUILD)/fake_home: fake_home.c sim.c sim.h fake_ncp.c fake_ncp.h fake_boot.c fake_boot.h fake_zr.c fake_zr.h hmac_sha256_host.c $(ZB)/src/zb_util.c $(ZB)/src/zb_zcl.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(ZB)/include -I$(ZB)/src -I$(CJSON) -I$(WEB_DIR) -o $@ fake_home.c sim.c fake_ncp.c fake_boot.c fake_zr.c hmac_sha256_host.c $(ZB)/src/zb_util.c $(ZB)/src/zb_zcl.c -lm
