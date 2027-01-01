// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_ota_slot.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_format.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_flash_partitions.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_rom_sys.h"
#include "nb_features.h"
#include "nb_fs.h"
#include "nb_ota_rules.h"
#include "nb_settings.h"
#include "psa/crypto.h"
#include "esp_private/esp_flash_internal.h"
#ifdef USE_TASMOTA
#include "esp_private/cache_utils.h"
#include "esp_rom_md5.h"
#include "rom/spi_flash.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/timer_group_reg.h"
#endif
#if CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME
#include "esp_secure_boot.h"
#include "rom/secure_boot.h"
#endif

#ifdef USE_TASMOTA
static const char *TAG = "ota";
#endif

#define SECTOR 4096u
#define MMU_PAGE 0x10000u       // a mapped segment keeps its offset within one
#define SIGNATURE_ROOM SECTOR   // after the image as its header counts it
#define APPLY_KEY "apply"
#define CHECKSUM_START 0xEF
#define WDT_KEY 0x50D83AA1      // unlocks the watchdogs' registers

static struct {
    const esp_partition_t *part;
    size_t base, size, written, erased;
    size_t keep;        // the running image, where the slot is shared with it
    bool single, foreign, any;
} s;

static size_t up(size_t n, size_t unit)
{
    return (n + unit - 1) / unit * unit;
}

static const esp_partition_t *first(esp_partition_subtype_t sub)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, sub, NULL);
}

// The only slot, as far as an update may use it. Tasmota has a layout with a
// slot of 1856 KB and all the rest for files; what our files leave free there
// (nb_fs.h) belongs to the slot, which is then as large as in the layout with
// one of 2880 KB. The bootloader needs to know nothing of it: an image that
// runs is never larger than the slot's own size. NULL: there are two.
static const esp_partition_t *only(void)
{
#ifdef USE_TASMOTA
    static esp_partition_t area;
    const esp_partition_t *run = esp_ota_get_running_partition(), *fs = nb_fs_area();
    if (esp_ota_get_next_update_partition(NULL) != run) {
        return NULL;
    }
    if (!area.size) {
        area = *run;
        const uint32_t end = area.address + area.size;
        const esp_partition_t *files = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                                                fs ? fs->label : "");
        if (files && files->address == end && fs->address > end) {
            area.size = fs->address - area.address;
        }
    }
    return &area;
#else
    return NULL; // a table of our own, with two
#endif
}

const char *slot_layout(void)
{
    return !esp_ota_get_next_update_partition(NULL) ? "none" : only() ? "single" : "two";
}

// An image's table of contents. ESP-IDF takes the number of segments from the
// file as it is and has room for so many.
static bool contents(const esp_partition_t *part, size_t base, esp_image_metadata_t *m)
{
    const esp_partition_pos_t pos = {.offset = part->address + base, .size = part->size - base};
    esp_image_header_t h;
    return esp_partition_read(part, base, &h, sizeof(h)) == ESP_OK && h.magic == ESP_IMAGE_HEADER_MAGIC &&
           h.segment_count <= ESP_IMAGE_MAX_SEGMENTS && esp_image_get_metadata(&pos, m) == ESP_OK;
}

// Where the running image ends.
static size_t running_end(const esp_partition_t *run)
{
    esp_image_metadata_t m;
    return contents(run, 0, &m) ? up(m.image_len + SIGNATURE_ROOM, SECTOR) : run->size;
}

size_t slot_room(void)
{
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL), *one = only();
    if (!next || !one) {
        return next ? next->size : 0;
    }
    const size_t room = one->size - up(running_end(one), MMU_PAGE);
    return room < next->size ? room : next->size; // it has to fit where it will run
}

esp_err_t slot_begin(size_t size, bool foreign, bool any)
{
    s.single = only() != NULL;
    s.part = s.single ? only() : esp_ota_get_next_update_partition(NULL);
    if (!s.part || (foreign && s.single)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
#ifndef USE_TASMOTA
    if (foreign) {
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (!size || size > slot_room()) {
        return ESP_ERR_INVALID_SIZE;
    }
    s.base = s.single ? (s.part->size - size) & ~(MMU_PAGE - 1) : 0;
    s.keep = s.single ? running_end(s.part) : 0;
    s.size = size;
    s.written = s.erased = 0;
    s.foreign = foreign;
    s.any = any;
    return ESP_OK;
}

esp_err_t slot_write(const void *data, size_t len)
{
    if (s.written + len > s.size) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t end = up(s.written + len, SECTOR);
    esp_err_t err = ESP_OK;
#ifdef USE_TASMOTA
    if (s.single) {
        // ESP-IDF refuses every write into the running slot. This one is
        // behind the running image, and slot_begin() made sure of it.
        if (s.base < s.keep) {
            return ESP_ERR_INVALID_STATE;
        }
        esp_flash_set_dangerous_write_protection(esp_flash_default_chip, false);
    }
#endif
    if (end > s.erased) {
        err = esp_partition_erase_range(s.part, s.base + s.erased, end - s.erased);
        s.erased = end;
    }
    if (err == ESP_OK) {
        err = esp_partition_write(s.part, s.base + s.written, data, len);
    }
#ifdef USE_TASMOTA
    if (s.single) {
        esp_flash_set_dangerous_write_protection(esp_flash_default_chip, true);
    }
#endif
    s.written += len;
    return err;
}

// ---- Behind the running image ---------------------------------------------------
//
// What the running image leaves free of its own slot belongs to nobody: the
// bootloader reads no further than the image, and an update goes into the other
// slot, or with one slot begins by ending whatever was here. So a file that is
// needed for a while can be here, and the version before stays where it is.

static esp_partition_mmap_handle_t s_mapped;

static size_t spare_base(void)
{
    static size_t base;
    base = base ? base : running_end(esp_ota_get_running_partition());
    return base;
}

size_t nb_ota_spare(void)
{
    return esp_ota_get_running_partition()->size - spare_base();
}

// In order, from 0 on.
esp_err_t nb_ota_spare_write(size_t at, const void *data, size_t len)
{
    static size_t erased;
    const esp_partition_t *run = esp_ota_get_running_partition();
    const size_t base = spare_base(), end = up(at + len, SECTOR);
    if (s_mapped || at + len > run->size - base) {
        return ESP_ERR_INVALID_STATE;
    }
    erased = at ? erased : 0;
    esp_err_t err = ESP_OK;
    // ESP-IDF refuses every write into the running slot, see slot_write().
    esp_flash_set_dangerous_write_protection(esp_flash_default_chip, false);
    if (end > erased) {
        err = esp_partition_erase_range(run, base + erased, end - erased);
        erased = end;
    }
    if (err == ESP_OK) {
        err = esp_partition_write(run, base + at, data, len);
    }
    esp_flash_set_dangerous_write_protection(esp_flash_default_chip, true);
    return err;
}

const void *nb_ota_spare_map(size_t size)
{
    const void *p = NULL;
    return esp_partition_mmap(esp_ota_get_running_partition(), spare_base(), size, ESP_PARTITION_MMAP_DATA, &p, &s_mapped) == ESP_OK ? p : NULL;
}

void nb_ota_spare_drop(void *image)
{
    (void)image;
    esp_partition_munmap(s_mapped);
    s_mapped = 0;
}

// ---- An image without our signature ------------------------------------------------
//
// ESP-IDF's own functions check our signature, which Tasmota's images don't
// have, nor those somebody built on their own. So the image's own hash is checked here, and the slot is selected by
// a record like the one ESP-IDF would write. Tasmota of 2023 has no hash, only
// the checksum every image has.

static bool checksum_ok(const esp_partition_t *part, size_t base, const esp_image_metadata_t *m)
{
    uint8_t *buf = heap_caps_malloc(SECTOR, MALLOC_CAP_8BIT), sum = CHECKSUM_START, want;
    bool ok = buf != NULL;
    for (int i = 0; ok && i < m->image.segment_count; i++) {
        const size_t from = m->segment_data[i] - part->address, len = m->segments[i].data_len;
        for (size_t at = 0; ok && at < len; at += SECTOR) {
            const size_t n = len - at < SECTOR ? len - at : SECTOR;
            ok = esp_partition_read(part, from + at, buf, n) == ESP_OK;
            for (size_t k = 0; ok && k < n; k++) {
                sum ^= buf[k];
            }
        }
    }
    heap_caps_free(buf);
    return ok && esp_partition_read(part, base + m->image_len - 1, &want, 1) == ESP_OK && sum == want;
}

// The image at `base` of a partition.
static bool intact(const esp_partition_t *part, size_t base, size_t size)
{
    esp_image_metadata_t m;
    if (!contents(part, base, &m) || m.image_len > size || m.image_len < 33) {
        return false;
    }
    if (!m.image.hash_appended) {
        return checksum_ok(part, base, &m);
    }
    uint8_t *buf = heap_caps_malloc(SECTOR, MALLOC_CAP_8BIT);
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = buf && psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS;
    const size_t body = m.image_len - 32;
    for (size_t at = 0; ok && at < body; at += SECTOR) {
        size_t n = body - at < SECTOR ? body - at : SECTOR;
        ok = esp_partition_read(part, base + at, buf, n) == ESP_OK && psa_hash_update(&op, buf, n) == PSA_SUCCESS;
    }
    uint8_t is[32], want[32];
    size_t len;
    ok = ok && psa_hash_finish(&op, is, sizeof(is), &len) == PSA_SUCCESS &&
         esp_partition_read(part, base + body, want, sizeof(want)) == ESP_OK && !memcmp(is, want, sizeof(is));
    psa_hash_abort(&op);
    heap_caps_free(buf);
    return ok;
}

bool slot_signed(void)
{
#if CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME
    esp_image_metadata_t m;
    uint8_t magic = 0;
    if (!contents(s.part, 0, &m)) {
        return true; // so damaged that nothing can be said of it
    }
    const size_t at = up(m.image_len, SECTOR);
    return at + SECTOR <= s.size && esp_partition_read(s.part, at, &magic, 1) == ESP_OK && magic == ETS_SECURE_BOOT_V2_SIGNATURE_MAGIC;
#else
    return s.size % 16; // 68 bytes behind an image that ends on a 16-byte boundary
#endif
}

void slot_drop(void)
{
    if (!s.single) { // with one slot it lies where nothing starts it
        esp_partition_erase_range(s.part, 0, SECTOR);
    }
}

static const esp_partition_t *otadata(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
}

static uint32_t select_crc(const esp_ota_select_entry_t *e)
{
    return esp_rom_crc32_le(UINT32_MAX, (const uint8_t *)&e->ota_seq, 4);
}

static esp_ota_select_entry_t select_entry(uint32_t seq, esp_ota_img_states_t state)
{
    esp_ota_select_entry_t n;
    memset(&n, 0xFF, sizeof(n));
    n.ota_seq = seq;
    n.ota_state = state;
    n.crc = select_crc(&n);
    return n;
}

static esp_err_t select_slot(const esp_partition_t *part, esp_ota_img_states_t state)
{
    const esp_partition_t *data = otadata();
    otar_record_t r[2];
    uint32_t slots = 0, seq;
    while (first(ESP_PARTITION_SUBTYPE_APP_OTA_MIN + slots)) {
        slots++;
    }
    if (!data || !slots) {
        return ESP_ERR_NOT_FOUND;
    }
    for (int i = 0; i < 2; i++) {
        esp_ota_select_entry_t e;
        esp_err_t err = esp_partition_read(data, (size_t)i * SECTOR, &e, sizeof(e));
        if (err != ESP_OK) {
            return err;
        }
        // As the bootloader has it (bootloader_common_ota_select_valid()).
        r[i] = (otar_record_t){.seq = e.ota_seq, .usable = e.ota_seq != UINT32_MAX && e.crc == select_crc(&e) &&
                                                           e.ota_state != ESP_OTA_IMG_INVALID && e.ota_state != ESP_OTA_IMG_ABORTED};
    }
    const size_t at = (size_t)otar_next_record(r, slots, (uint32_t)(part->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN), &seq) * SECTOR;
    const esp_ota_select_entry_t n = select_entry(seq, state);
    esp_err_t err = esp_partition_erase_range(data, at, SECTOR);
    return err == ESP_OK ? esp_partition_write(data, at, &n, sizeof(n)) : err;
}

esp_err_t slot_select_other(void)
{
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!other || other == esp_ota_get_running_partition()) {
        return ESP_ERR_NOT_FOUND;
    }
    const esp_err_t err = esp_ota_set_boot_partition(other);
    return err != ESP_OK && intact(other, 0, other->size) ? select_slot(other, ESP_OTA_IMG_UNDEFINED) : err;
}

bool slot_has_rescue(void)
{
    return first(ESP_PARTITION_SUBTYPE_APP_FACTORY) != NULL;
}

esp_err_t slot_select_rescue(void)
{
    // Without a record the bootloader starts the factory app.
    const esp_partition_t *data = otadata();
    return slot_has_rescue() && data ? esp_partition_erase_range(data, 0, data->size) : ESP_ERR_NOT_FOUND;
}

// ---- The end of an update ------------------------------------------------------------

#if CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME
// The chips with this scheme have no key of ours in the image as far as ESP-IDF
// goes: it takes the one from the signature of the version that runs. One that
// somebody built on their own would then take nothing of the project's any more,
// or everything of its own maker's. So the project's key is known here by its
// hash, and ESP-IDF only does the arithmetic.
extern const uint8_t PROJECT_KEY[] asm("_binary_signing_key_rsa_digest_bin_start");
esp_err_t verify_rsa_signature_block(const ets_secure_boot_signature_t *sig, const uint8_t *digest,
                                     const ets_secure_boot_sig_block_t *trusted); // secure_boot_rsa_signature.c

// At the start ESP-IDF looks for that signature, and a version without one ends
// there. It does nothing else as long as the chip's own secure boot is off.
void __wrap_esp_secure_boot_init_checks(void);
void __wrap_esp_secure_boot_init_checks(void)
{
}

static bool sha256_of(const esp_partition_t *part, size_t from, size_t len, uint8_t out[32])
{
    uint8_t *buf = heap_caps_malloc(SECTOR, MALLOC_CAP_8BIT);
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = buf && psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS;
    for (size_t at = 0; ok && at < len; at += SECTOR) {
        const size_t n = len - at < SECTOR ? len - at : SECTOR;
        ok = esp_partition_read(part, from + at, buf, n) == ESP_OK && psa_hash_update(&op, buf, n) == PSA_SUCCESS;
    }
    size_t n;
    ok = ok && psa_hash_finish(&op, out, 32, &n) == PSA_SUCCESS;
    psa_hash_abort(&op);
    heap_caps_free(buf);
    return ok;
}

static bool verified(const esp_partition_t *part, size_t base, size_t size)
{
    esp_image_metadata_t m;
    if (base + size > part->size || !contents(part, base, &m)) {
        return false;
    }
    // The signature is behind the image, in the next sector, and signs all before it.
    const size_t body = up(m.image_len, SECTOR);
    ets_secure_boot_signature_t *sig = body + SECTOR <= size ? heap_caps_malloc(sizeof(*sig), MALLOC_CAP_8BIT) : NULL;
    uint8_t digest[32], key[32];
    size_t n;
    const ets_secure_boot_sig_block_t *b = sig ? &sig->block[0] : NULL;
    const bool ok = sig && esp_partition_read(part, base + body, sig, sizeof(*sig)) == ESP_OK &&
                    b->magic_byte == ETS_SECURE_BOOT_V2_SIGNATURE_MAGIC && b->version == ESP_SECURE_BOOT_V2_RSA &&
                    psa_crypto_init() == PSA_SUCCESS &&
                    psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)&b->key, sizeof(b->key), key, sizeof(key), &n) == PSA_SUCCESS &&
                    !memcmp(key, PROJECT_KEY, sizeof(key)) && sha256_of(part, base, body, digest) &&
                    verify_rsa_signature_block(sig, digest, b) == ESP_OK;
    heap_caps_free(sig);
    return ok;
}
#else
static bool verified(const esp_partition_t *part, size_t base, size_t size)
{
    const esp_partition_pos_t pos = {.offset = part->address + base, .size = part->size - base};
    esp_image_metadata_t m;
    return base + size <= part->size && esp_image_verify(ESP_IMAGE_VERIFY, &pos, &m) == ESP_OK &&
           m.image_len <= size;
}
#endif

int slot_official(void)
{
    // A check that finds no memory fails like a wrong signature.
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 32 * 1024) {
        return -1;
    }
    const esp_partition_t *run = esp_ota_get_running_partition();
    return verified(run, 0, run->size);
}

esp_err_t slot_end(void)
{
    if (s.written != s.size) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s.foreign) {
        // Not on trial: there may be nothing to go back to.
        return intact(s.part, 0, s.size) ? select_slot(s.part, ESP_OTA_IMG_UNDEFINED) : ESP_ERR_OTA_VALIDATE_FAILED;
    }
    if (!s.single) {
#if CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME
        return (s.any || verified(s.part, 0, s.size)) && intact(s.part, 0, s.size) ? select_slot(s.part, ESP_OTA_IMG_NEW)
                                                                                    : ESP_ERR_OTA_VALIDATE_FAILED;
#else
        const esp_err_t err = esp_ota_set_boot_partition(s.part);
        return err == ESP_ERR_OTA_VALIDATE_FAILED && s.any && intact(s.part, 0, s.size) ? select_slot(s.part, ESP_OTA_IMG_NEW) : err;
#endif
    }
    const bool is_signed = verified(s.part, s.base, s.size);
    if (!is_signed && !(s.any && intact(s.part, s.base, s.size))) {
        return ESP_ERR_OTA_VALIDATE_FAILED;
    }
    char note[40];
    snprintf(note, sizeof(note), "%u %u %d", (unsigned)s.base, (unsigned)s.size, !is_signed);
    return nb_sys_set_str(APPLY_KEY, note);
}

#ifndef USE_TASMOTA

bool slot_apply(void)
{
    return true;
}

bool slot_can_split(void)
{
    return false;
}

esp_err_t slot_split(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

#else

typedef struct {
    uint32_t from, to, size;    // the copy
    uint32_t select;            // where the bootloader's choice is kept, two sectors
    uint32_t *record;           // the choice to write at the end, a sector
    uint32_t *table;            // another partition table to write before it, or NULL
    uint32_t *buf, *back;       // a sector each
} job_t;

// Writes one sector and reads it back.
static bool IRAM_ATTR __attribute__((noinline)) put_sector(uint32_t to, const uint32_t *data, uint32_t *back)
{
    for (int tries = 0; tries < 4; tries++) {
        esp_rom_spiflash_erase_sector(to / SECTOR);
        esp_rom_spiflash_write(to, data, SECTOR);
        esp_rom_spiflash_read(to, back, SECTOR);
        uint32_t differ = 0;
        for (uint32_t i = 0; i < SECTOR / 4; i++) {
            differ |= data[i] ^ back[i];
        }
        if (!differ) {
            return true;
        }
    }
    return false;
}

// From here on the flash may not be read through the cache: this is in RAM,
// uses the stack and ROM functions only, and ends with a reset.
static void IRAM_ATTR __attribute__((noinline, noreturn)) copy_and_reset(const job_t *in)
{
    const job_t j = *in;
    spi_flash_disable_interrupts_caches_and_other_cpu();
    // Nothing feeds the watchdogs any more.
    for (int g = 0; g < 2; g++) {
        REG_WRITE(TIMG_WDTWPROTECT_REG(g), WDT_KEY);
        REG_WRITE(TIMG_WDTFEED_REG(g), 1);
        REG_WRITE(TIMG_WDTCONFIG0_REG(g), 0);
    }
    REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, WDT_KEY);
    REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
    esp_rom_spiflash_config_readmode(ESP_ROM_SPIFLASH_FASTRD_MODE);
    esp_rom_spiflash_unlock();
    // Without a choice the bootloader starts the factory app: the rescue.
    esp_rom_spiflash_erase_sector(j.select / SECTOR);
    esp_rom_spiflash_erase_sector(j.select / SECTOR + 1);
    bool good = true;
    for (uint32_t done = 0; done < j.size && good; done += SECTOR) {
        // Towards the front of the flash from the first sector on, towards its
        // end from the last: the two may overlap.
        const uint32_t at = j.to < j.from ? done : j.size - SECTOR - done;
        esp_rom_spiflash_read(j.from + at, j.buf, SECTOR);
        good = put_sector(j.to + at, j.buf, j.back);
    }
    if (good && j.table) {
        // Nothing at all starts without a table, so this never gives up.
        while (!put_sector(ESP_PARTITION_TABLE_OFFSET, j.table, j.back)) {
        }
    }
    if (good) {
        put_sector(j.select, j.record, j.back);
    }
    esp_rom_software_reset_system();
    for (;;) {
    }
}

// ---- From one slot to two ---------------------------------------------------------
//
// The table of a new installation (partitions.csv) in the place of one of
// Tasmota's with its rescue system and one slot. Settings, the bootloader's
// choice and the files are at the same places in both, so only the running
// image moves, to where the second slot begins. The rescue system stays as it
// is, in the first slot, until an update is written over it.
//
// A power cut meets one of these:
//  - while the image is copied: no choice, so the rescue system starts;
//  - while the table is written: nothing starts any more. That is one sector,
//    a tenth of a second or so, and the only moment there is no way back from;
//  - after that and before the choice: the first slot starts, which still has
//    the rescue system.

#define SPLIT "two"
#define BOOTLOADER_SIZE 15920

static const esp_partition_info_t TWO[] = {
    {ESP_PARTITION_MAGIC, PART_TYPE_DATA, PART_SUBTYPE_DATA_WIFI, {0x9000, 0x5000}, "nvs", 0},
    {ESP_PARTITION_MAGIC, PART_TYPE_DATA, PART_SUBTYPE_DATA_OTA, {0xE000, 0x2000}, "otadata", 0},
    {ESP_PARTITION_MAGIC, PART_TYPE_APP, PART_SUBTYPE_OTA_FLAG, {0x10000, 0x1D0000}, "app0", 0},
    {ESP_PARTITION_MAGIC, PART_TYPE_APP, PART_SUBTYPE_OTA_FLAG + 1, {0x1E0000, 0x1D0000}, "app1", 0},
    {ESP_PARTITION_MAGIC, PART_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, {0x3B0000, 0x50000}, "spiffs", 0},
};
#define TWO_SECOND 3    // the slot the image moves to
#define TWO_ROWS (sizeof(TWO) / sizeof(TWO[0]))

// The checksums of the tables this was tried with, and of the bootloader: one
// that reads a table in another way would leave a board that can't start.
static const uint8_t TABLES[][8] = {
    {0x8a, 0xde, 0xfa, 0x12, 0x18, 0xe9, 0x5b, 0x2c}, // a slot of 2880 KB
    {0x8e, 0x73, 0xa1, 0x16, 0xa4, 0xe8, 0xa5, 0x97}, // of 2048 KB
    {0x50, 0x88, 0xda, 0xd4, 0xf4, 0x2d, 0x90, 0x3d}, // of 1856 KB
};
static const uint8_t BOOTLOADERS[][8] = {
    {0x0c, 0x81, 0xe7, 0xb6, 0x50, 0xbe, 0x25, 0xb8},
};

static bool one_of(const uint8_t (*list)[8], size_t n, const uint8_t *what)
{
    for (size_t i = 0; i < n; i++) {
        if (!memcmp(list[i], what, 8)) {
            return true;
        }
    }
    return false;
}

static bool known_board(void)
{
    uint8_t sum[32];
    // ESP-IDF has compared the table with its checksum, the row after the last.
    if (esp_flash_read(NULL, sum, ESP_PARTITION_TABLE_OFFSET + TWO_ROWS * sizeof(TWO[0]) + ESP_PARTITION_MD5_OFFSET, 16) != ESP_OK ||
        !one_of(TABLES, sizeof(TABLES) / sizeof(TABLES[0]), sum)) {
        return false;
    }
    size_t len = 0;
    uint8_t *buf = heap_caps_malloc(BOOTLOADER_SIZE, MALLOC_CAP_8BIT);
    const bool ok = buf && esp_flash_read(NULL, buf, ESP_BOOTLOADER_OFFSET, BOOTLOADER_SIZE) == ESP_OK &&
                    psa_crypto_init() == PSA_SUCCESS &&
                    psa_hash_compute(PSA_ALG_SHA_256, buf, BOOTLOADER_SIZE, sum, sizeof(sum), &len) == PSA_SUCCESS;
    heap_caps_free(buf);
    return ok && one_of(BOOTLOADERS, sizeof(BOOTLOADERS) / sizeof(BOOTLOADERS[0]), sum);
}

bool slot_can_split(void)
{
    static int8_t known = -1;
    if (known < 0) {
        known = only() && slot_has_rescue() && known_board();
    }
    return known;
}

esp_err_t slot_split(void)
{
    return slot_can_split() ? nb_sys_set_str(APPLY_KEY, SPLIT) : ESP_ERR_NOT_SUPPORTED;
}

// The table as it lies in the flash, a sector.
static void table_of_two(uint32_t *sector)
{
    uint8_t *at = (uint8_t *)sector, *sum = at + sizeof(TWO);
    memset(at, 0xFF, SECTOR);
    memcpy(at, TWO, sizeof(TWO));
    sum[0] = sum[1] = ESP_PARTITION_MAGIC_MD5 & 0xFF;
    md5_context_t md5;
    esp_rom_md5_init(&md5);
    esp_rom_md5_update(&md5, at, sizeof(TWO));
    esp_rom_md5_final(sum + ESP_PARTITION_MD5_OFFSET, &md5);
}

bool slot_apply(void)
{
    char note[40];
    unsigned base = 0, size = 0, any = 0;
    if (!nb_sys_get_str(APPLY_KEY, note, sizeof(note)) || !note[0]) {
        return true;
    }
    // Once only, whatever comes of it.
    nb_sys_set_str(APPLY_KEY, NULL);
    const esp_partition_t *run = only();
    const bool split = !strcmp(note, SPLIT);
    if (split) {
        size = run ? running_end(run) : 0;
        if (!slot_can_split() || size > TWO[TWO_SECOND].pos.size || !intact(run, 0, size)) {
            ESP_LOGE(TAG, "This board can't have two slots; leaving it as it is");
            return false;
        }
    } else if (!run || sscanf(note, "%u %u %u", &base, &size, &any) < 2 || base % MMU_PAGE || base < running_end(run) ||
        size > run->size - base || !(any ? intact(run, base, size) : verified(run, base, size))) {
        ESP_LOGE(TAG, "The waiting update can't be used; staying with this version");
        return true;
    }
    const esp_partition_t *data = otadata();
    uint32_t *mem[4];
    for (int i = 0; i < 3 + split; i++) {
        mem[i] = heap_caps_malloc(SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!mem[i]) {
            return !split;
        }
    }
    // Only with the rescue to fall back on.
    if (!slot_has_rescue() || !data || data->size < 2 * SECTOR) {
        ESP_LOGE(TAG, "No rescue system in the flash; staying with this version");
        return !split;
    }
    memset(mem[0], 0xFF, SECTOR);
    const esp_ota_select_entry_t e = select_entry(split ? 2 : 1, ESP_OTA_IMG_UNDEFINED);
    memcpy(mem[0], &e, sizeof(e));
    if (split) {
        table_of_two(mem[3]);
    }
    ESP_LOGI(TAG, "%s (%u bytes); the bridge restarts by itself", split ? "Changing to two slots" : "Installing the update", size);
    // This start has used up why it happened, and the next one is the same update's.
    nb_sys_set_restart_reason(nb_sys_recorded_restart_reason());
    esp_rom_delay_us(20000); // let that line out
    const job_t j = {.from = run->address + base, .to = split ? TWO[TWO_SECOND].pos.offset : run->address,
                     .size = (uint32_t)up(size, SECTOR), .select = data->address, .record = mem[0],
                     .table = split ? mem[3] : NULL, .buf = mem[1], .back = mem[2]};
    copy_and_reset(&j);
}

#endif
