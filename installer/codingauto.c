/* USB installer only. Exit 0 unchanged, 10 changed, 20 error. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#ifndef TEST_CODING
#define HMI "/dev/eeprom/Coding/Cod_Master/HMI"
#define TOOL "/opt/bin/codingtool"
#else
#define HMI "HMI"
#define TOOL "./codingtool"
#endif
#define BACKUP "AADUMP" /* installer runs this helper from the USB root */

enum { SIZE = 120, BYTE = 0x13, MASK = 0x38, ACTIVE = 0x08 };

static uint32_t crc32(uint32_t crc, const unsigned char *p, size_t n)
{
    while (n--) {
        int i;
        crc ^= *p++;
        for (i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}

/* Fingerprint the actual coding table provider, independent of HMI overlays.
   This CRC identifies a build. It is unrelated to the CIC coding CRC. */
static int known_tool(void)
{
    unsigned char buf[4096];
    uint32_t crc = 0xffffffffu;
    size_t n, total = 0;
    FILE *f = fopen(TOOL, "rb");
    if (!f) return 0;
    while ((n = fread(buf, 1, sizeof buf, f)) != 0) {
        total += n;
        crc = crc32(crc, buf, n);
    }
    if (ferror(f)) total = 0;
    fclose(f);
    crc ^= 0xffffffffu;
    printf("REMOTE_HMI TOOL size=%lu crc=%08lx\n", (unsigned long)total, (unsigned long)crc);
    return (total == 163692 && crc == 0xa7cbd3b7u) ||
           (total == 155896 && crc == 0xc69caf2au);
}

static int state(void)
{
    char line[256], value[40], code[20], extra;
    FILE *f = popen(TOOL " get gHMI fREMOTE_HMI", "r");
    int result = -1;
    if (!f) return -1;
    if (fgets(line, sizeof line, f) &&
        sscanf(line, " codingtool set gHMI fREMOTE_HMI %39s # %19s %c",
               value, code, &extra) == 2) {
        if (!strcmp(value, "vNICHT_AKTIV") && !strcmp(code, "0x0")) result = 0;
        if (!strcmp(value, "vAKTIV") && !strcmp(code, "0x1")) result = ACTIVE;
        if (!strcmp(value, "vRESTRICTED") && !strcmp(code, "0x2")) result = 0x10;
    }
    if (fgetc(f) != EOF || ferror(f)) result = -1;
    if (pclose(f) != 0) result = -1;
    return result;
}

static int load(const char *path, unsigned char *data)
{
    FILE *f = fopen(path, "rb");
    int ok;
    if (!f) return 0;
    ok = fread(data, 1, SIZE, f) == SIZE && fgetc(f) == EOF && !ferror(f);
    return fclose(f) == 0 && ok;
}

static int matches(const char *path, const unsigned char *expected)
{
    unsigned char data[SIZE];
    return load(path, data) && !memcmp(data, expected, SIZE);
}

static int backup(const unsigned char *data)
{
    char path[96];
    int fd, ok;
    uint32_t id = crc32(0xffffffffu, data, SIZE) ^ 0xffffffffu;
    snprintf(path, sizeof path, BACKUP "/HMI-%08lx.bin", (unsigned long)id);
    printf("REMOTE_HMI BACKUP %s\n", path);
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return errno == EEXIST && matches(path, data);
    ok = write(fd, data, SIZE) == SIZE && fsync(fd) == 0;
    if (close(fd) || !ok || !matches(path, data)) {
        unlink(path);
        return 0;
    }
    return 1;
}

static int store_block(const unsigned char *data)
{
    int fd = open(HMI, O_WRONLY);
    int ok;
    if (fd < 0) return 0;
    ok = write(fd, data, SIZE) == SIZE;
    return close(fd) == 0 && ok;
}

static int activate(void)
{
    unsigned char before[SIZE], after[SIZE];
    int current = state();
    if (current == ACTIVE) { puts("REMOTE_HMI ALREADY_ACTIVE"); return 0; }
    if (current == 0x10) { puts("REMOTE_HMI SKIP_RESTRICTED"); return 0; }
    if (current != 0 || !load(HMI, before) || (before[BYTE] & MASK)) {
        puts("REMOTE_HMI SKIP_UNKNOWN_STATE");
        return 0;
    }
    if (!backup(before)) { puts("REMOTE_HMI BACKUP_FAILED"); return 20; }
    memcpy(after, before, SIZE);
    after[BYTE] |= ACTIVE; /* field was verified zero */
    if (!matches(HMI, before)) { puts("REMOTE_HMI CHANGED_EXTERNALLY"); return 20; }
    if (store_block(after) && matches(HMI, after) && state() == ACTIVE) {
        puts("REMOTE_HMI ACTIVATED_VERIFIED");
        return 10;
    }
    puts("REMOTE_HMI VERIFY_FAILED");
    /* Never overwrite a concurrent change to another field. */
    if (matches(HMI, before)) puts("REMOTE_HMI UNCHANGED");
    else if (matches(HMI, after) && store_block(before) && matches(HMI, before))
        puts("REMOTE_HMI RESTORED");
    else puts("REMOTE_HMI CHECK_BACKUP");
    return 20;
}

int main(void)
{
    if (!known_tool()) { puts("REMOTE_HMI SKIP_UNKNOWN_TOOL"); return 0; }
    return activate();
}
