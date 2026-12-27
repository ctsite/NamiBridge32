// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_fs.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_littlefs.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "files";
#define LABEL "spiffs"
#define USED (320 * 1024) // on a board that had Tasmota
#define PATH_MAX_LEN 96

static bool s_ready;

static bool path_of(char *out, const char *name, const char *suffix)
{
    int n = snprintf(out, PATH_MAX_LEN, NB_FS_DIR "/%s%s", name, suffix);
    return n > 0 && n < PATH_MAX_LEN;
}

const esp_partition_t *nb_fs_area(void)
{
    static esp_partition_t area;
    if (!area.size) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, LABEL);
        if (!p) {
            return NULL;
        }
        area = *p;
#if CONFIG_IDF_TARGET_ESP32
        if (area.size > USED) {
            area.address += area.size - USED;
            area.size = USED;
        }
#endif
    }
    return &area;
}

esp_err_t nb_fs_init(bool format)
{
    if (s_ready) {
        return ESP_OK;
    }
    const esp_vfs_littlefs_conf_t cfg = {
        .base_path = "/fs",
        .partition = nb_fs_area(),
        .format_if_mount_failed = format,
    };
    esp_err_t err = cfg.partition ? esp_vfs_littlefs_register(&cfg) : ESP_ERR_NOT_FOUND;
    if (err != ESP_OK && !format) {
        ESP_LOGW(TAG, "No file system of ours yet; it waits until this version has shown that it stays");
        return err;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "No file system: %s; devices and triggers will not be kept", esp_err_to_name(err));
        return err;
    }
    if (mkdir(NB_FS_DIR, 0775) != 0 && errno != EEXIST) {
        ESP_LOGE(TAG, "Can't make %s: %s", NB_FS_DIR, strerror(errno));
        return ESP_FAIL;
    }
    s_ready = true;
    size_t total, used;
    nb_fs_usage(&total, &used);
    ESP_LOGI(TAG, "File system ready, %u of %u KB used", (unsigned)(used / 1024), (unsigned)(total / 1024));
    return ESP_OK;
}

bool nb_fs_ready(void)
{
    return s_ready;
}

void nb_fs_usage(size_t *total, size_t *used)
{
    *total = *used = 0;
    if (s_ready) {
        esp_littlefs_partition_info(nb_fs_area(), total, used);
    }
}

char *nb_fs_read(const char *name, size_t max, size_t *len)
{
    char path[PATH_MAX_LEN];
    struct stat st;
    if (!s_ready || !path_of(path, name, "") || stat(path, &st) != 0 || st.st_size > (off_t)max) {
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    char *text = f ? malloc((size_t)st.st_size + 1) : NULL;
    size_t n = text ? fread(text, 1, (size_t)st.st_size, f) : 0;
    if (f) {
        fclose(f);
    }
    if (!text || n != (size_t)st.st_size) {
        free(text);
        return NULL;
    }
    text[n] = 0;
    if (len) {
        *len = n;
    }
    return text;
}

FILE *nb_fs_begin(const char *name)
{
    char path[PATH_MAX_LEN];
    if (!s_ready || !path_of(path, name, ".new")) {
        return NULL;
    }
    FILE *f = fopen(path, "wb");
    char *end = f || errno != ENOENT ? NULL : strrchr(path, '/');
    if (end) { // its folder; right after Tasmota nothing has made it yet
        *end = 0;
        mkdir(path, 0775);
        *end = '/';
        f = fopen(path, "wb");
    }
    return f;
}

esp_err_t nb_fs_commit(const char *name, FILE *f, bool ok)
{
    char from[PATH_MAX_LEN], to[PATH_MAX_LEN];
    if (!f || !path_of(from, name, ".new") || !path_of(to, name, "")) {
        return ESP_ERR_INVALID_ARG;
    }
    ok = ok && !ferror(f) && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(from, to) != 0) {
        ESP_LOGE(TAG, "Can't write %s: %s", name, strerror(errno));
        unlink(from);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t nb_fs_write(const char *name, const void *data, size_t len)
{
    FILE *f = nb_fs_begin(name);
    return f ? nb_fs_commit(name, f, fwrite(data, 1, len, f) == len) : ESP_FAIL;
}

esp_err_t nb_fs_remove(const char *name)
{
    char path[PATH_MAX_LEN];
    return s_ready && path_of(path, name, "") && unlink(path) == 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void nb_fs_list(const char *dir, void (*each)(const char *file, size_t size, void *ctx), void *ctx)
{
    char path[PATH_MAX_LEN];
    if (!s_ready || !path_of(path, dir, "")) {
        return;
    }
    mkdir(path, 0775);
    DIR *d = opendir(path);
    if (!d) {
        return;
    }
    const struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char file[PATH_MAX_LEN];
        struct stat st;
        if (e->d_type != DT_REG || snprintf(file, sizeof(file), "%s/%s", path, e->d_name) >= (int)sizeof(file) ||
            stat(file, &st) != 0) {
            continue;
        }
        each(e->d_name, (size_t)st.st_size, ctx);
    }
    closedir(d);
}
