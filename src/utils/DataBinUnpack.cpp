// Copyright 2007,2008  Segher Boessenkool  <segher@kernel.crashing.org>
// Licensed under the terms of the GNU GPL, version 2
// http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt

// w3irdv 2026 - hybrid beast evolved from segher's tachtig + some inputs from Dk_Skual's SaveGameManager GX


#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <utils/DataBin.h>
#include <utils/LanguageUtils.h>
#include <utils/StatManager.h>


#define ERROR(s)                                       \
    do {                                               \
        snprintf(global_error_message, ERROR_BUFFER_LENGTH, "%s", s); \
        return (DBIN_ERR);                             \
    } while (0)

extern char global_error_message[ERROR_BUFFER_LENGTH];

static FILE *fp;
static u32 n_files;
static u32 files_size;
static u32 total_size;
static u8 header[0xf0c0];

static u8 sd_iv_[16];

size_t ouput_base_path_len;

static perm_mode use_perm_mode;

static bool signature_ok;

static int extract_errors;
static char first_extract_error[ERROR_BUFFER_LENGTH];

/// @return 0x660 if it is not one of the modes that the console uses: the game may not be able to use the file
static uint16_t perm_to_mode(u8 perm) {
    uint16_t mode;
    u32 i;

    mode = 0;
    for (i = 0; i < 3; i++) {
        mode <<= 4;
        if (perm & 0x20)
            mode |= 2;
        if (perm & 0x10)
            mode |= 4;
        perm <<= 2;
    }

    for (const uint16_t used : {0x600, 0x640, 0x644, 0x660, 0x666})
        if (mode == used)
            return mode;
    return 0x660;
}

static error_state extract_title_id(u64 *titleid) {


    u8 md5_file[16];
    u8 md5_calc[16];
    u32 bnrSize;

    errno = 0;
    memset(header, 0, 0xf0c0);
    if (fread(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error reading file header: %s"), errno == 0 ? _("Probably trying to read beyond file size") : strerror(errno));
        return DBIN_ERR;
    }

    memcpy(sd_iv_, DataBin::sd_iv, 16);
    aes_cbc_dec(DataBin::sd_key, sd_iv_, header, sizeof header, header);
    memcpy(md5_file, header + 0x0e, 16);
    memcpy(header + 0x0e, DataBin::md5_blanker, 16);
    md5(header, sizeof header, md5_calc);

    if (memcmp(md5_file, md5_calc, 0x10) != 0)
        ERROR(_("Error: MD5 mismatch"));

    bnrSize = be32(header + 8); //bnrSize
    if (bnrSize < 0x72a0 || bnrSize > 0xf0a0 || (bnrSize - 0x60a0) % 0x1200 != 0)
        ERROR(_("Error: bad file header size"));

    *titleid = be64(header);

    return DBIN_OK;
}


/// @brief An error that does not stop the extraction of the other files
static void count_extract_error(void) {
    if (extract_errors++ == 0)
        memcpy(first_extract_error, global_error_message, sizeof first_extract_error);
    DataBin::writeLog("%s", global_error_message);
}

static error_state set_output_perm(u8 perm) {
    if (use_perm_mode == USE_PERMS_FROM_DATA_BIN) {
        StatManager::apply_default_owner(DataBin::output_path, perm_to_mode(perm)); // an error is not one of the extraction: the file is left with 666, and counted there
        return DBIN_OK;
    }
    if (chmod(DataBin::output_path, 0666)) {
        fatal(_("Error setting permissions for file %s: %s"), DataBin::output_path, strerror(errno));
        return DBIN_ERR;
    }
    return DBIN_OK;
}

static error_state write_output_file(const u8 *data, u32 size, u8 perm) {
    FILE *out = fopen(DataBin::output_path, "wb");
    if (out && use_perm_mode == USE_PERMS_FROM_DATA_BIN) { // in vWii, a file only accepts another owner while it is empty
        fclose(out);
        set_output_perm(perm);
        out = fopen(DataBin::output_path, "wb");
    }
    if (!out) {
        fatal(_("Error opening file %s: %s"), DataBin::output_path, strerror(errno));
        return DBIN_ERR;
    }
    bool written = size == 0 || fwrite(data, size, 1, out) == 1;
    if (!written)
        fatal(_("Error writing file %s: %s"), DataBin::output_path, strerror(errno));
    if (fclose(out) != 0 && written) {
        fatal(_("Error closing file %s: %s"), DataBin::output_path, strerror(errno));
        written = false;
    }
    if (!written) {
        unlink(DataBin::output_path);
        return DBIN_ERR;
    }
    return use_perm_mode == SET_PERMS_TO_666 ? set_output_perm(perm) : DBIN_OK;
}

static error_state do_main(void) {

    u8 md5_file[16];
    u8 md5_calc[16];
    u32 bnrSize;
    char dir[17];

    memset(header, 0, 0xf0c0);

    //! decrypt the header
    if (fread(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error reading file header: %s"), strerror(errno));
        return DBIN_ERR;
    }
    memcpy(sd_iv_, DataBin::sd_iv, 16);
    aes_cbc_dec(DataBin::sd_key, sd_iv_, header, sizeof header, header);

    //! check MD5
    memcpy(md5_file, header + 0x0e, 16);
    memcpy(header + 0x0e, DataBin::md5_blanker, 16);
    md5(header, sizeof header, md5_calc);

    if (memcmp(md5_file, md5_calc, 0x10) != 0)
        ERROR(_("Error: MD5 mismatch"));

    //! read the tid & banner.bin size
    bnrSize = be32(header + 8); //bnrSize
    if (bnrSize < 0x72a0 || bnrSize > 0xf0a0 || (bnrSize - 0x60a0) % 0x1200 != 0)
        ERROR(_("Error: bad file header size"));

    u64 tid = be64(header);

    snprintf(dir, sizeof dir, "%016llx", tid);

    if (mkdir(DataBin::output_path, 0666)) {
        if (errno != EEXIST) {
            fatal(_("Error creating folder %s: %s"), DataBin::output_path, strerror(errno));
            return DBIN_ERR;
        }
    }

    u8 bnrPerm = header[0x0c];
    u8 attr = header[0x0d]; // ... was not set to any value in in twintig/pack, set to 0 in SaveGameManagerGX
    u8 type = 1;            //header[0x0e]; is file/main header. We know is a file.

    snprintf(DataBin::output_path + ouput_base_path_len, sizeof DataBin::output_path - ouput_base_path_len, "/banner.bin");

    DataBin::writeLog("file: size=%08x perm=%02x attr=%02x type=%02x name=%s", bnrSize, bnrPerm, attr, type, "banner.bin");
    DataBin::showDataBinOperations(RESTORE);

    if (write_output_file(header + 0x20, bnrSize, bnrPerm) == DBIN_ERR)
        count_extract_error();

    return DBIN_OK;
}


static error_state do_backup_header(void) {
    u8 header[0x80];

    if (fread(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error reading Bk header: %s"), strerror(errno));
        return DBIN_ERR;
    }

    if (be32(header + 4) != 0x426b0001)
        ERROR(_("Error: no Bk header"));
    if (be32(header) != 0x70)
        ERROR(_("Error: wrong Bk header size"));

    //LOG("NG id: %08x\n", be32(header + 8));

    n_files = be32(header + 0x0c);
    files_size = be32(header + 0x10);
    total_size = be32(header + 0x1c);

    // total_size is untrusted; the sig-check path computes an unsigned data_size =
    // total_size - 0x340, which would wrap to a huge value if total_size < 0x340.
    if (total_size < 0x340)
        ERROR(_("Error: bad backup header (total_size too small)"));

    //LOG("%d files\n", n_files);

    return DBIN_OK;
}

static bool is_unsafe_name(const char *name) {
    if (name[0] == '/')
        return true;
    const char *component = name;
    while (component != NULL) {
        if (*component == '/')
            component++;
        if (strncmp(component, "..", 2) == 0 && (component[2] == '/' || component[2] == '\0'))
            return true;
        component = strchr(component, '/');
    }
    return false;
}

static error_state check_file_header(const u8 *header) {
    const char *name = (const char *) header + 11;

    if (be32(header) != 0x03adf17e)
        ERROR(_("Error: bad file header magic number"));

    // The entry name is an untrusted 0x44-byte field (bytes 0x0b..0x4e, before the AES IV
    // at 0x50). Require a terminator within it (else %s reads past the header) and reject
    // any name that could escape the restore directory via path traversal. Names are
    // relative paths and legitimately contain '/', so only a ".." folder and a leading '/' are barred.
    if (memchr(name, '\0', 0x44) == NULL)
        ERROR(_("Error: bad file header (unterminated name)"));
    if (is_unsafe_name(name))
        ERROR(_("Error: unsafe entry name in data.bin"));

    if (header[10] != 1 && header[10] != 2)
        ERROR(_("Error: unhandled file type"));

    return DBIN_OK;
}

static error_state extract_file(u8 *header, const char *name, u32 size, u32 rounded_size) {
    u8 *data = (u8 *) malloc(rounded_size > 0 ? rounded_size : 1);
    if (!data) {
        fatal(_("Error: cannot malloc"));
        return DBIN_ERR;
    }
    if (rounded_size > 0 && fread(data, rounded_size, 1, fp) != 1) {
        fatal(_("Error reading file %s: %s"), name, strerror(errno));
        free(data);
        return DBIN_ERR;
    }

    aes_cbc_dec(DataBin::sd_key, header + 0x50, data, rounded_size, data);

    const error_state ret = write_output_file(data, size, header[8]);
    free(data);
    return ret;
}

static error_state extract_folder(u8 perm) {
    if (mkdir(DataBin::output_path, 0666)) {
        if (errno != EEXIST) {
            fatal(_("Error creating folder %s: %s"), DataBin::output_path, strerror(errno));
            return DBIN_ERR;
        }
    }
    return set_output_perm(perm);
}

/// @brief DBIN_ERR means that the next ones cannot be found
static error_state do_file(void) {
    u8 header[0x80];
    u32 size;
    u32 rounded_size;
    u8 perm, attr, type;
    char *name;
    long next;

    if (fread(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error reading file header: %s"), strerror(errno));
        return DBIN_ERR;
    }

    if (check_file_header(header) == DBIN_ERR)
        return DBIN_ERR;

    size = be32(header + 4);
    perm = header[8];
    attr = header[9];
    type = header[10];
    name = (char *) header + 11;

    DataBin::writeLog("file: size=%08x perm=%02x attr=%02x type=%02x name=%s", size, perm, attr, type, name);
    memset(DataBin::output_path + ouput_base_path_len, 0, 1);
    DataBin::showDataBinOperations(RESTORE);

    snprintf(DataBin::output_path + ouput_base_path_len, sizeof DataBin::output_path - ouput_base_path_len, "/%s", name);

    rounded_size = type == 1 ? (size + 63) & ~63 : 0;
    next = ftell(fp) + (long) rounded_size;

    if ((type == 1 ? extract_file(header, name, size, rounded_size) : extract_folder(perm)) == DBIN_ERR) {
        count_extract_error();
        if (fseek(fp, next, SEEK_SET) != 0) {
            fatal(_("Error reading file header: %s"), strerror(errno));
            return DBIN_ERR;
        }
    }

    memset(DataBin::output_path + ouput_base_path_len, 0, 1);
    return DBIN_OK;
}

static error_state check_signature(u64 position, u64 file_size) {
    u8 sig[0x40];
    u8 ng_cert[0x180];
    u8 ap_cert[0x180];
    u8 hash[0x14];
    u8 *data;
    u32 data_size;

    signature_ok = false;
    data_size = total_size - 0x340;

    if (position + sizeof sig + sizeof ng_cert + sizeof ap_cert > file_size || 0xf0c0 + (u64) data_size > file_size)
        return DBIN_OK;

    if (fseek(fp, (long) position, SEEK_SET) != 0) {
        fatal(_("Error reading signature: %s"), strerror(errno));
        return DBIN_ERR;
    }
    if (fread(sig, sizeof sig, 1, fp) != 1) {
        fatal(_("Error reading signature: %s"), strerror(errno));
        return DBIN_ERR;
    }
    if (fread(ng_cert, sizeof ng_cert, 1, fp) != 1) {
        fatal(_("Error reading NG cert: %s"), strerror(errno));
        return DBIN_ERR;
    }
    if (fread(ap_cert, sizeof ap_cert, 1, fp) != 1) {
        fatal(_("Error reading AP cert: %s"), strerror(errno));
        return DBIN_ERR;
    }

    data = (u8 *) malloc(data_size);
    if (!data) {
        fatal(_("Error: cannot malloc"));
        return DBIN_ERR;
    }
    errno = 0;
    fseek(fp, 0xf0c0, SEEK_SET);
    if (fread(data, data_size, 1, fp) != 1) {
        fatal(_("Error reading data for sig check: %s"), errno == 0 ? _("Probably trying to read beyond file size") : strerror(errno));
        free(data);
        return DBIN_ERR;
    }
    sha(data, data_size, hash);
    sha(hash, 20, hash);
    free(data);

    signature_ok = (check_ec(ng_cert, ap_cert, sig, hash) != 0);

    return DBIN_OK;
}

/// @param end where the signature is
static error_state read_file_headers(std::vector<DataBin::s_file> &entries, u64 &end, u64 &data_bin_size) {
    u8 file_header[0x80];
    u64 title_id;
    u64 position = 0xf0c0 + 0x80;
    long file_size;

    if (fseek(fp, 0, SEEK_END) != 0 || (file_size = ftell(fp)) < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fatal(_("Error reading file header: %s"), strerror(errno));
        return DBIN_ERR;
    }

    if (extract_title_id(&title_id) == DBIN_ERR || do_backup_header() == DBIN_ERR)
        return DBIN_ERR;
    entries.push_back({"banner.bin", be32(header + 8)});

    for (u32 i = 0; i < n_files; i++) {
        errno = 0;
        if (fseek(fp, (long) position, SEEK_SET) != 0 || fread(file_header, sizeof file_header, 1, fp) != 1) {
            fatal(_("Error reading file header: %s"), errno == 0 ? _("Probably trying to read beyond file size") : strerror(errno));
            return DBIN_ERR;
        }
        if (check_file_header(file_header) == DBIN_ERR)
            return DBIN_ERR;

        position += sizeof file_header;
        if (file_header[10] == 1) {
            position += ((u64) be32(file_header + 4) + 63) & ~(u64) 63;
            entries.push_back({(char *) file_header + 11, be32(file_header + 4)});
        }
        if (position > (u64) file_size) {
            fatal(_("Error reading file %s: %s"), (char *) file_header + 11, _("Probably trying to read beyond file size"));
            return DBIN_ERR;
        }
    }

    end = position;
    data_bin_size = (u64) file_size;
    return DBIN_OK;
}

static error_state check_contents(void) {
    std::vector<DataBin::s_file> entries;
    u64 end, data_bin_size;

    if (read_file_headers(entries, end, data_bin_size) == DBIN_ERR)
        return DBIN_ERR;
    return check_signature(end, data_bin_size);
}

/// @brief The files that unpack writes, without the folders
/// @param src_data_bin
/// @return empty if it cannot be read: verify() tells why
std::vector<DataBin::s_file> DataBin::get_files(const char *src_data_bin) {

    std::vector<s_file> entries;
    u64 end, data_bin_size;

    fp = fopen(src_data_bin, "rb");
    if (!fp)
        return entries;

    if (read_file_headers(entries, end, data_bin_size) == DBIN_ERR)
        entries.clear();
    fclose(fp);
    return entries;
}

/**
 * @brief Read the whole data.bin without writing anything. DBIN_ERR means that it cannot be extracted
 *
 * @param src_data_bin
 * @param valid_signature false if the signature is missing or does not match the contents
 * @param error_message
 * @return error_state
 */
error_state DataBin::verify(const char *src_data_bin, bool *valid_signature, char *&error_message) {

    error_message = global_error_message;
    snprintf(global_error_message, ERROR_BUFFER_LENGTH, "DBIN_OK");

    signature_ok = false;
    *valid_signature = false;

    fp = fopen(src_data_bin, "rb");
    if (!fp) {
        fatal(_("Error opening file %s: %s"), src_data_bin, strerror(errno));
        return DBIN_ERR;
    }

    error_state ret = check_contents();
    fclose(fp);

    *valid_signature = signature_ok;
    return ret;
}

error_state DataBin::get_title_id(const char *src_data_bin, u64 *title_id, char *&error_message) {

    error_message = global_error_message;
    snprintf(global_error_message, ERROR_BUFFER_LENGTH, "DBIN_OK");

    fp = fopen(src_data_bin, "rb");
    if (!fp) {
        fatal(_("Error opening file %s: %s"), src_data_bin, strerror(errno));
        return DBIN_ERR;
    }

    if (extract_title_id(title_id) == DBIN_ERR) {
        fclose(fp);
        return DBIN_ERR;
    }

    fclose(fp);
    return DBIN_OK;
}

/**
 * @brief Perform some magic & size tests on the .bin file to check if it is a valid savedata. Always return DBIN_OK unless the file is not found. fatal updates error_message in case the calling function wants to know the check that has failed
 * 
 * @param data_bin 
 * @param is_savedata 
 * @param error_message 
 * @return error_state 
 */
error_state DataBin::check_if_bin_file_is_savedata(const char *src_data_bin, bool *is_savedata, char *&error_message) {

    error_message = global_error_message;
    snprintf(global_error_message, ERROR_BUFFER_LENGTH, "DBIN_OK");

    *is_savedata = false;

    fp = fopen(src_data_bin, "rb");
    if (!fp) {
        fatal(_("Error opening file %s: %s"), src_data_bin, strerror(errno));
        return DBIN_ERR;
    }

    if (fseek(fp, 0xf0c0, SEEK_SET) != 0) {
        fatal(_("Error seeking Bk header: %s"), strerror(errno));
        goto return_ok;
    }

    u8 header[0x80];
    errno = 0;
    if (fread(header, sizeof header, 1, fp) != 1) {
        fatal(_("Error reading Bk header: %s"), errno == 0 ? _("Probably trying to read beyond file size") : strerror(errno));
        goto return_ok;
    }

    if (be32(header + 4) != 0x426b0001) {
        fatal(_("Error: no Bk header"));
        goto return_ok;
    }

    if (be32(header) != 0x70) {
        fatal(_("Error: wrong Bk header size"));
        goto return_ok;
    }

    u8 file_magic_id[4];
    errno = 0;
    if (fread(file_magic_id, sizeof file_magic_id, 1, fp) != 1) {
        fatal(_("Error reading file magic id: %s"), errno == 0 ? _("Probably trying to read beyond file size") : strerror(errno));
        goto return_ok;
    }

    if (be32(file_magic_id) != 0x03adf17e) {
        fatal(_("Error: no file magic id"));
        goto return_ok;
    }

    // all checks ok
    *is_savedata = true;

return_ok:
    fclose(fp);
    return DBIN_OK;
}

/// @brief A file with an error does not stop the others. Then it returns DBIN_ERR, and files_with_errors is not 0
/// @param perm_mode with USE_PERMS_FROM_DATA_BIN, the files also get the default owner of StatManager. The permissions of target_path are left to the caller
error_state DataBin::unpack(const char *src_data_bin, const char *target_path, perm_mode perm_mode, char *&error_message) {

    u32 i;

    use_perm_mode = perm_mode;

    error_message = global_error_message;
    snprintf(global_error_message, ERROR_BUFFER_LENGTH, "DBIN_OK");

    logBuffer.clear();
    current_file = total_files = 1;
    files_with_errors = extract_errors = 0;

    ouput_base_path_len = strlen(target_path);

    snprintf(DataBin::output_path, sizeof DataBin::output_path, "%s", target_path);
    snprintf(DataBin::input_path, sizeof DataBin::input_path, "%s", src_data_bin);

    fp = fopen(src_data_bin, "rb");
    if (!fp) {
        fatal(_("Error opening file %s: %s"), src_data_bin, strerror(errno));
        return DBIN_ERR;
    }

    if (do_main() == DBIN_ERR) {
        fclose(fp);
        return DBIN_ERR;
    }
    if (do_backup_header() == DBIN_ERR) {
        fclose(fp);
        return DBIN_ERR;
    }

    total_files = (int) n_files + 1;
    for (i = 0; i < n_files; i++) {
        current_file = (int) i + 2;
        if (do_file() == DBIN_ERR) {
            fclose(fp);
            return DBIN_ERR;
        }
        checkAbortButtons();
    }

    fclose(fp);

    DataBin::output_path[ouput_base_path_len] = 0;
    if (use_perm_mode == SET_PERMS_TO_666 && set_output_perm(0) == DBIN_ERR)
        count_extract_error();

    if (extract_errors > 0) {
        files_with_errors = extract_errors;
        fatal(_("%s\n\nFiles with errors: %d"), first_extract_error, files_with_errors);
        return DBIN_ERR;
    }

    DataBin::writeLog(signature_ok ? _("Signature OK") : _("The signature is not valid"));

    DataBin::writeLog(_("\n >>>> Extraction OK"));
    DataBin::writeLog(_("\n Press any button to continue"));
    DataBin::showDataBinOperations(RESTORE);

    return DBIN_OK;
}
