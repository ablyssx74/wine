/* Registering the tray item (winetrayitem) with the system. The Deskbar finds the item's code through a MIME database
 * entry that names the file, and writing that entry needs a file the user can write to. On a system whose program
 * folders are read-only (V\OS: /system), the item is copied to the user's cache folder and that copy is registered. */
#ifndef WINE_HAIKU_TRAY_REGISTER_H
#define WINE_HAIKU_TRAY_REGISTER_H

#include <FindDirectory.h>
#include <Mime.h>
#include <Path.h>

#include <stdio.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

/* The file to register: item_path itself when it can be written, else an up to date copy in the cache folder. */
static inline std::string wine_tray_register(const char *item_path)
{
    std::string use = item_path;
    struct stat from;

    if (access(item_path, W_OK) != 0 && stat(item_path, &from) == 0) {
        BPath cache;
        if (find_directory(B_USER_CACHE_DIRECTORY, &cache, true) == B_OK) {
            std::string dir = std::string(cache.Path()) + "/vos-wine";
            std::string copy = dir + "/winetrayitem";
            struct stat to;
            mkdir(dir.c_str(), 0755);
            if (stat(copy.c_str(), &to) != 0 || to.st_size != from.st_size || to.st_mtime < from.st_mtime) {
                std::string part = copy + ".new";
                FILE *in = fopen(item_path, "rb"), *out = fopen(part.c_str(), "wb");
                bool ok = in != NULL && out != NULL;
                char buffer[16384];
                size_t n;
                while (ok && (n = fread(buffer, 1, sizeof(buffer), in)) > 0)
                    ok = fwrite(buffer, 1, n, out) == n;
                if (in != NULL) fclose(in);
                if (out != NULL && fclose(out) != 0) ok = false;
                if (ok && chmod(part.c_str(), 0755) == 0 && rename(part.c_str(), copy.c_str()) == 0) {
                    /* the type and signature attributes of the new file, then the database entry below */
                    update_mime_info(copy.c_str(), false, true, B_UPDATE_MIME_INFO_FORCE_UPDATE_ALL);
                    use = copy;
                } else {
                    unlink(part.c_str());
                    fprintf(stderr, "wine tray: could not copy the tray item to %s\n", dir.c_str());
                }
            } else
                use = copy;
        }
    }
    create_app_meta_mime(use.c_str(), false, true, true);
    return use;
}

#endif
