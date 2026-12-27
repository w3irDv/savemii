// Copyright 2007-2009  Segher Boessenkool  <segher@kernel.crashing.org>
// Licensed under the terms of the GNU GPL, version 2
// http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

// w3irdv 2026 - hybrid beast evolved from segher's twintig + some inputs from Dk_Skual's SaveGameManager GX

#define _DEFAULT_SOURCE

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utils/DataBin.h>
#include <utils/LanguageUtils.h>

#define MAXFILES 1000

#define ERROR(s)                                                      \
    do {                                                              \
        snprintf(global_error_message, ERROR_BUFFER_LENGTH, "%s", s); \
        return (DBIN_ERR);                                            \
    } while (0)

extern char global_error_message[ERROR_BUFFER_LENGTH];

static FILE *fp;

static u8 header[0xf0c0];

static u32 n_files;
static u32 files_size;

static u8 files[MAXFILES][0x80];
static char src[MAXFILES][256];

static u8 sd_iv_[16];

static size_t input_path_len = 0;

static error_state perm_from_path(const char *path, u8 *perm) {
    struct stat sb;
    mode_t mode;
    u32 i;

    if (stat(path, &sb)) {
        fatal(_("Error getting stat for %s: %s"), path, strerror(errno));
        return DBIN_ERR;
    }

    *perm = 0;
    mode = sb.st_mode;
    for (i = 0; i < 3; i++) {
        *perm <<= 2;
        if (mode & 0200)
            *perm |= 2;
        if (mode & 0400)
            *perm |= 1;
        mode <<= 3;
    }

    return DBIN_OK;
}

static error_state do_main(u64 title_id, FILE *toc) {

    memset(header, '\0', sizeof(header));

    wbe64(header, title_id);

    char name[267];
    FILE *in;

    if (toc) {
        if (!fgets(name, sizeof name, toc)) {
            fatal(_("Error reading toc: %s"), strerror(errno));
            return DBIN_ERR;
        }
        name[strlen(name) - 1] = 0; // get rid of linefeed
    } else {
        snprintf(name, 267, "%s/banner.bin", DataBin::input_path);
    }

    u8 perm;
    if (perm_from_path(name, &perm) == DBIN_ERR)
        return DBIN_ERR;
    header[0x0c] = (toc ? 0x35 : perm);
    u8 tmp8 = 0;
    header[0xd] = tmp8;

    // we need the size of banner
    struct stat sb;
    u32 banner_size = 0;
    if (stat(name, &sb)) {
        fatal(_("Error getting stat for %s: %s"), name, strerror(errno));
        return DBIN_ERR;
    }
    banner_size = sb.st_size;

    if (banner_size < 0x72a0 || banner_size > 0xf0a0 || (banner_size - 0x60a0) % 0x1200 != 0) {
        fatal(_("Error: wrong size of banner.bin: %u bytes"), banner_size);
        return DBIN_ERR;
    }

    wbe32(header + 8, banner_size);

    in = fopen(name, "rb");
    if (!in) {
        fatal(_("Error opening file %s: %s"), name, strerror(errno));
        return DBIN_ERR;
    }
    if (fread(header + 0x20, banner_size, 1, in) != 1) {
        fatal(_("Error reading file %s: %s"), name, strerror(errno));
        return DBIN_ERR;
    }
    fclose(in);

    DataBin::writeLog("file: sz=%08x perm=%02x attr=%02x type=%02x name=%s",
                      banner_size, perm, 0, 1, toc ? "banner.bin" : name + input_path_len + 1);
    DataBin::showDataBinOperations(BACKUP);

    memcpy(header + 0xe, DataBin::md5_blanker, 16);

    //!encrypt the header
    u8 md5_calc[16];
    md5(header, sizeof header, md5_calc);
    memcpy(header + 0x0e, md5_calc, 16);
    memcpy(sd_iv_, DataBin::sd_iv, 16);
    aes_cbc_enc(DataBin::sd_key, sd_iv_, header, sizeof header, header);

    if (fwrite(header, 0xf0c0, 1, fp) != 1) {
        fatal(_("Error writing main header: %s"), strerror(errno));
        return DBIN_ERR;
    }

    return DBIN_OK;
}

static error_state find_files_recursive(const char *path) {
    DIR *dir;
    struct dirent *de;
    char name[256]; // was 53 when using relative paths
    u32 len;
    int is_dir;
    u8 *p;
    struct stat sb;
    u32 size;

    dir = opendir(path ? path : ".");
    if (!dir) {
        fatal(_("Error opening dir %s: %s"), path ? path : ".", strerror(errno));
        return DBIN_ERR;
    }

    while ((de = readdir(dir))) {
        if (strcmp(de->d_name, ".") == 0)
            continue;
        if (strcmp(de->d_name, "..") == 0)
            continue;
        if (strncmp(de->d_name, "###", 3) == 0)
            continue;

        if (path == 0)
            len = snprintf(name, sizeof name, "%s", de->d_name);
        else
            len = snprintf(name, sizeof name, "%s/%s", path,
                           de->d_name);

        if (len >= sizeof name) {
            fatal(_("Error: path too long: %s"), name);
            closedir(dir);
            return DBIN_ERR;
        }

        if (strcmp(name + input_path_len + 1, "banner.bin") == 0)
            continue;

        if (strlen(name + input_path_len + 1) >= 0x44) { // https://wiibrew.org/wiki/Savegame_Files
            fatal(_("Error: file name too long for arxiving: %s"), name + input_path_len + 1);
            closedir(dir);
            return DBIN_ERR;
        }

        if (de->d_type != DT_REG && de->d_type != DT_DIR) {
            fatal(_("Error: not a regular file or a directory: %s"), de->d_name);
            closedir(dir);
            return DBIN_ERR;
        }

        is_dir = (de->d_type == DT_DIR);

        if (is_dir)
            size = 0;
        else {
            if (stat(name, &sb)) {
                fatal(_("Error getting stat for %s: %s"), name, strerror(errno));
                closedir(dir);
                return DBIN_ERR;
            }
            size = sb.st_size;
        }

        if (n_files >= MAXFILES) {
            fatal(_("Error: too many files to archive (max %d)"), MAXFILES);
            closedir(dir);
            return DBIN_ERR;
        }
        strcpy(src[n_files], name);

        p = files[n_files++];
        wbe32(p, 0x3adf17e);
        wbe32(p + 4, size);
        u8 perm;
        if (perm_from_path(name, &perm) == DBIN_ERR)
            return DBIN_ERR;
        p[8] = perm;
        p[0x0a] = is_dir ? 2 : 1;
        strcpy((char *) p + 0x0b, name + input_path_len + 1); // bounded by the >= 0x44 name check above
        // maybe fill up with dirt

        size = round_up(size, 0x40);
        files_size += 0x80 + size;

        if (de->d_type == DT_DIR)
            if (find_files_recursive(name) == DBIN_ERR) {
                closedir(dir);
                return DBIN_ERR;
            }
    }

    if (closedir(dir)) {
        fatal(_("Error closing dir %s: %s"), path, strerror(errno));
        return DBIN_ERR;
    }

    return DBIN_OK;
}

static int compar_files(const void *a, const void *b) {
    return strcmp((char *) a + 0x0b, (char *) b + 0x0b);
}

static int compar_src(const void *a, const void *b) {
    return strcmp((char *) a, (char *) b);
}

static error_state find_files(void) {
    n_files = 0;
    files_size = 0;

    memset(files, 0, sizeof files);

    memset(DataBin::input_path + input_path_len, 0, 1);
    if (find_files_recursive(DataBin::input_path) == DBIN_ERR)
        return DBIN_ERR;

    qsort(files, n_files, 0x80, compar_files);
    // w3irdv: qsort src is also needed
    qsort(src, n_files, 0x100, compar_src);

    return DBIN_OK;
}

static u32 wiggle_name(char *name) {
    // XXX: encode embedded zeroes, etc.
    return strlen(name);
}

static error_state find_files_toc(FILE *toc) {
    n_files = 0;
    files_size = 0;

    memset(files, 0, sizeof files);

    u32 len;
    int is_dir;
    u8 *p;
    struct stat sb;
    u32 size;

    char line[256];

    while (fgets(line, sizeof line, toc)) {
        line[strlen(line) - 1] = 0; // get rid of linefeed

        char *name;
        for (name = line; *name; name++)
            if (*name == ' ')
                break;
        if (!*name)
            ERROR(_("Error: no space in TOC line"));
        *name = 0;
        name++;

        len = wiggle_name(name);
        if (len >= 53) {
            fatal(_("Error: wiggle - path too long: %s"), name);
            return DBIN_ERR;
        }

        if (stat(line, &sb)) {
            fatal(_("Error getting stat for %s: %s"), line, strerror(errno));
            return DBIN_ERR;
        }

        is_dir = S_ISDIR(sb.st_mode);

        size = (is_dir ? 0 : sb.st_size);

        if (n_files >= MAXFILES) {
            fatal(_("Error: too many files to archive (max %d)"), MAXFILES);
            return DBIN_ERR;
        }
        strcpy(src[n_files], line);

        p = files[n_files++];
        wbe32(p, 0x3adf17e);
        wbe32(p + 4, size);
        p[8] = 0x35; // rwr-r-
        p[0x0a] = is_dir ? 2 : 1;
        memcpy(p + 0x0b, name, len);
        // maybe fill up with dirt

        size = round_up(size, 0x40);
        files_size += 0x80 + size;
    }

    if (ferror(toc)) {
        fatal(_("Error reading toc: %s"), strerror(errno));
        return DBIN_ERR;
    }

    return DBIN_OK;
}

static error_state do_backup_header(u64 title_id) {
    u8 header[0x80];

    memset(header, 0, sizeof header);

    wbe32(header, 0x70);
    wbe32(header + 4, 0x426b0001);
    wbe32(header + 8, DataBin::ng_id);
    wbe32(header + 0x0c, n_files);
    wbe32(header + 0x10, files_size);
    wbe32(header + 0x1c, files_size + 0x3c0);

    wbe64(header + 0x60, title_id);
    memcpy(header + 0x68, DataBin::ng_mac, 6);

    if (fwrite(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error writing Bk header: %s"), strerror(errno));
        return DBIN_ERR;
    }

    return DBIN_OK;
}

static error_state do_file(u32 file_no) {
    u8 *header;
    u32 size;
    u32 rounded_size;
    u8 perm, attr, type;
    char *name;
    u8 *data;
    FILE *in;

    header = files[file_no];

    size = be32(header + 4);
    perm = header[8];
    attr = header[9];
    type = header[10];
    name = (char *) header + 11;

    DataBin::writeLog(
            "file: size=%08x perm=%02x attr=%02x type=%02x name=%s",
            size, perm, attr, type, name);
    DataBin::showDataBinOperations(BACKUP);

    if (fwrite(header, 0x80, 1, fp) != 1) {
        fatal(_("Error writing file header %d: %s"), file_no, strerror(errno));
        return DBIN_ERR;
    }

    char *from = src[file_no];

    if (type == 1 && size > 0) {
        rounded_size = round_up(size, 0x40);

        data = (u8 *) malloc(rounded_size);
        if (!data) {
            fatal(_("Error: cannot malloc"));
            return DBIN_ERR;
        }

        in = fopen(from, "rb");
        if (!in) {
            fatal(_("Error opening file %s: %s"), from, strerror(errno));
            free(data);
            return DBIN_ERR;
        }
        if (fread(data, size, 1, in) != 1) {
            fatal(_("Error reading file %s: %s"), from, strerror(errno));
            free(data);
            fclose(in);
            return DBIN_ERR;
        }
        fclose(in);

        memset(data + size, 0, rounded_size - size);

        aes_cbc_enc(DataBin::sd_key, header + 0x50, data, rounded_size, data);

        if (fwrite(data, rounded_size, 1, fp) != 1) {
            fatal(_("Error writing file data %d: %s"), file_no, strerror(errno));
            free(data);
            return DBIN_ERR;
        }

        free(data);
    }
    return DBIN_OK;
}

static void make_ec_cert(u8 *cert, u8 *sig, char *signer, char *name, u8 *priv,
                         u32 key_id) {
    memset(cert, 0, 0x180);
    wbe32(cert, 0x10002);
    memcpy(cert + 4, sig, 60);
    strcpy((char *) cert + 0x80, signer);
    wbe32(cert + 0xc0, 2);
    strcpy((char *) cert + 0xc4, name);
    wbe32(cert + 0x104, key_id);
    ec_priv_to_pub(priv, cert + 0x108);
}

static error_state do_sig(void) {
    u8 sig[0x40];
    u8 ng_cert[0x180];
    u8 ap_cert[0x180];
    u8 hash[0x14];
    u8 ap_priv[30];
    u8 ap_sig[60];
    char signer[64];
    char name[64];
    u8 *data;
    u32 data_size;

    sprintf(signer, "Root-CA00000001-MS00000002");
    sprintf(name, "NG%08x", DataBin::ng_id);
    make_ec_cert(ng_cert, DataBin::ng_sig, signer, name, DataBin::ng_priv, DataBin::ng_key_id);

    memset(ap_priv, 0, sizeof ap_priv);
    ap_priv[10] = 1;

    memset(ap_sig, 81, sizeof ap_sig); // temp

    sprintf(signer, "Root-CA00000001-MS00000002-NG%08x", DataBin::ng_id);
    sprintf(name, "AP%08x%08x", 1, 2);
    make_ec_cert(ap_cert, ap_sig, signer, name, ap_priv, 0);

    sha(ap_cert + 0x80, 0x100, hash);
    generate_ecdsa(ap_sig, ap_sig + 30, DataBin::ng_priv, hash);
    make_ec_cert(ap_cert, ap_sig, signer, name, ap_priv, 0);

    data_size = files_size + 0x80;

    data = (u8 *) malloc(data_size);
    if (!data) {
        fatal(_("Error: cannot malloc"));
        return DBIN_ERR;
    }
    fseek(fp, 0xf0c0, SEEK_SET);
    if (fread(data, data_size, 1, fp) != 1) {
        fatal(_("Error reading data for sig check"));
        free(data);
        return DBIN_ERR;
    }
    sha(data, data_size, hash);
    sha(hash, 20, hash);
    free(data);

    generate_ecdsa(sig, sig + 30, ap_priv, hash);
    wbe32(sig + 60, 0x2f536969);

    if (fwrite(sig, sizeof sig, 1, fp) != 1) {
        fatal(_("Error writing sig: %s"), strerror(errno));
        return DBIN_ERR;
    }
    if (fwrite(ng_cert, sizeof ng_cert, 1, fp) != 1) {
        fatal(_("Error writing NG cert: %s"), strerror(errno));
        return DBIN_ERR;
    }
    if (fwrite(ap_cert, sizeof ap_cert, 1, fp) != 1) {
        fatal(_("Error writing AP cert: %s"), strerror(errno));
        return DBIN_ERR;
    }

    DataBin::writeLog(_("Signature OK"));
    DataBin::showDataBinOperations(BACKUP);

    return DBIN_OK;
}

error_state DataBin::pack(const char *srcdir, const char *data_bin, u64 title_id, const char *toc_file_path, char *&error_message) {

    /// TOC FILE FORMAT
    /*
path_to_banner.bin
path_to_file path_in_data.bin
path_to_dir path_in_data.bin
path_to_dir/file path_in_data.bin    
*/

    logBuffer.clear();
    current_file = total_files = 1;

    error_message = global_error_message;
    snprintf(global_error_message, ERROR_BUFFER_LENGTH, "DBIN_OK");

    snprintf(DataBin::output_path, sizeof DataBin::output_path, "%s", data_bin);
    snprintf(DataBin::input_path, sizeof DataBin::input_path, "%s", srcdir);
    input_path_len = strlen(input_path);

    u32 i;

    FILE *toc = 0;
    if (toc_file_path != NULL) {
        toc = fopen(toc_file_path, "r");
        if (!toc) {
            fatal(_("Error opening file %s: %s"), toc_file_path, strerror(errno));
            return DBIN_ERR;
        }
    }

    fp = fopen(data_bin, "wb+");
    if (!fp) {
        fatal(_("Error opening file %s: %s"), data_bin, strerror(errno));
        return DBIN_ERR;
    }

    if (do_main(title_id, toc) == DBIN_ERR) {
        fclose(fp);
        return DBIN_ERR;
    }

    if (toc) {
        if (find_files_toc(toc) == DBIN_ERR) {
            fclose(fp);
            fclose(toc);
            return DBIN_ERR;
        }
    } else {
        if (find_files() == DBIN_ERR) {
            fclose(fp);
            return DBIN_ERR;
        }
    }

    if (do_backup_header(title_id) == DBIN_ERR) {
        fclose(fp);
        if (toc)
            fclose(toc);
        return DBIN_ERR;
    }

    DataBin::total_files = (int) n_files + 1;
    for (i = 0; i < n_files; i++) {
        DataBin::current_file = (int) i + 2;
        if (do_file(i) == DBIN_ERR) {
            fclose(fp);
            if (toc)
                fclose(toc);
            return DBIN_ERR;
        }
    }

    if (do_sig() == DBIN_ERR) {
        fclose(fp);
        if (toc)
            fclose(toc);
        return DBIN_ERR;
    }

    if (fclose(fp) != 0) {
        fatal(_("Error closing file %s: %s"), data_bin, strerror(errno));
        if (toc)
            fclose(toc);
        return DBIN_ERR;
    }


    if (toc) {
        if (fclose(toc) != 0) {
            fatal(_("Error closing file %s: %s"), toc_file_path, strerror(errno));
            return DBIN_ERR;
        }
    }


    DataBin::writeLog(_("\n >>>> Archiving OK"));
    DataBin::writeLog(_("\n Press any button to continue"));
    DataBin::showDataBinOperations(BACKUP);

    return DBIN_OK;
}
