/*
 * Micro OS — the configuration of the board.
 *
 * The files of /etc are the configuration: a file name is the key, the
 * content is the value, and a program reads them through the VFS as it reads
 * any other file. The store behind them (the key-value store of the port) is
 * the copy that survives a restart and a formatted volume: the boot writes
 * back every key that /etc lost.
 *
 * The file wins over the store. A person edits /etc, and the next boot (or
 * `config sync`) saves the files; a key of the store that /etc does not have
 * is written back from the store. That way the two sides converge without a
 * timestamp and without a journal.
 */
#ifndef MICRO_OS_CONFIG_CONFIG_H
#define MICRO_OS_CONFIG_CONFIG_H

#include "kernel/types.h"

/* The directory of the configuration. */
#define CONFIG_DIR "/etc"

/* The key: a file name; the store gives a key 15 characters. */
#define CONFIG_KEY_MAX 16

/* The value: one line of text, as the store keeps a string. */
#define CONFIG_VALUE_MAX 128

/* The most keys one pass looks at. */
#define CONFIG_MAX_KEYS 16

/*
 * A place where the configuration survives a restart: the key-value store of
 * the port, a table in the tests. `next` walks the keys from the index 0 and
 * answers -2 after the last one; the other negative codes are real errors.
 * `erase` forgets the key a probe wrote; it is NULL in a table that has no
 * way to remove a key.
 */
struct config_store {
    int (*load)(const char *key, char *value, k_size_t size);
    int (*save)(const char *key, const char *value);
    int (*next)(k_size_t index, char *key, k_size_t size);
    int (*erase)(const char *key);
};

/* Install the store of the platform, or take it away with NULL. */
void config_use_store(const struct config_store *store);

/* Install the store of the port, the one the board keeps across a restart. */
void config_store_use_platform(void);

/* The installed store, NULL when the board has none. */
const struct config_store *config_store_get(void);

/*
 * Whether the installed store can keep a key at all. A store that is there
 * and empty answers its walk with -2, exactly like a port that keeps
 * nothing, so an empty walk is followed by a write and an erase of one
 * reserved key. The answer is false for a machine without a store (x86-64),
 * where the files of /etc are the only settings.
 */
bool config_store_usable(void);

/*
 * Write the keys of the store that `dir` does not have. A file that is there
 * is left alone: the file is the newer truth. Returns the number of the
 * files written, or a negative error when the directory cannot be read.
 */
int config_restore(const char *dir);

/*
 * Save every file of `dir` into the store. Returns the number of the keys
 * saved, or a negative error when the directory cannot be read.
 */
int config_persist(const char *dir);

/* Restore, then persist: the file and the store end up the same. */
int config_sync(const char *dir);

/*
 * Read `/etc/timezone` (or `dir/timezone`) and apply it to the wall clock.
 * The file holds an offset such as `UTC+3` or `UTC-5`; a missing file, an
 * empty file or a name that is not an offset leaves the clock at UTC. Returns
 * 0 when an offset was applied, 1 when UTC was kept, or a negative error when
 * the file could not be read.
 */
int config_tz_load(const char *dir);

/*
 * Install the store of the port and register the `config` command of the
 * shell. The boot calls this once, before it restores /etc.
 */
int config_register(void);

#endif /* MICRO_OS_CONFIG_CONFIG_H */
