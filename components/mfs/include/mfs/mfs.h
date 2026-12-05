/*
 * Micro OS — MicroFS (MFS).
 *
 * The filesystem of the board, implemented as described in
 * docs/memory.md. The volume is divided into three sections:
 *
 *   +-----------------------+---------------+--------+
 *   |         DATA          |     META      |  INFO  |
 *   +-----------------------+---------------+--------+
 *   0                  META_start      INFO_start    N
 *
 * The addresses of the sections are not stored as constants, they are
 * computed from the size of the volume, so a volume of any capacity
 * works the same way.
 *
 * DATA   the contents of the files and of the directories
 * META   the bitmap of the free blocks and the table of the inodes
 * INFO   the header of the filesystem
 *
 * A version 3 volume puts the map of the free blocks at the top of META,
 * next to INFO, and the table of the records below it: the table then grows
 * downwards into the data section and never moves the map, and a record
 * keeps its address for the life of the volume (ADR 0038). A version 1 and
 * 2 volume keeps the map at the start of META and the table after it, with
 * the table taking the whole of META.
 */
#ifndef MICRO_OS_MFS_MFS_H
#define MICRO_OS_MFS_MFS_H

#include "kernel/blockdev.h"
#include "kernel/types.h"

#include <stddef.h>

#define MFS_MAGIC 0x4D465331u /* "MFS1" */
/*
 * The format of today and the ones of the volumes that came before it.
 *
 * A version 1 volume keeps 16-byte records with no time in them; a version
 * 2 volume keeps 32-byte records with the two moments of Unix seconds; a
 * version 3 volume keeps 64-byte records with the moments, the group of the
 * object and a checksum of the record, and its table of the records is
 * sized by the number of the records instead of by a share of the volume
 * (ADR 0038). A version 4 volume is a version 3 volume with a journal in
 * META (ADR 0047): the layout of the table and the record is the one of 3.
 * The mount reads all four, and nothing is rewritten to make an old volume
 * new: a record of version 1 and 2 has no place for what it does not have,
 * so the group is read as zero and the table keeps the size it was
 * formatted with (ADR 0013, ADR 0038, ADR 0047).
 */
#define MFS_VERSION 3
#define MFS_VERSION_JOURNAL 4
#define MFS_VERSION_TIME 2
#define MFS_VERSION_LEGACY 1
#define MFS_BLOCK_SIZE 1024

/*
 * The features of the volume. A volume of an older system does not have
 * the bits set and is mounted the way it always was.
 */
#define MFS_FEATURE_CRC 0x0001u        /* the header carries a checksum */
#define MFS_FEATURE_TIME 0x0002u       /* the records carry mtime and ctime */
#define MFS_FEATURE_RECORD_CRC 0x0004u /* every record carries its checksum */
#define MFS_FEATURE_JOURNAL 0x0008u    /* META holds the journal (ADR 0047) */
#define MFS_INODE_SIZE 64

/* The flags of mfs_format_ex(). */
#define MFS_FORMAT_JOURNAL 0x1u /* write a version 4 volume (ADR 0047) */
#define MFS_INODE_SIZE_TIME 32
#define MFS_INODE_SIZE_LEGACY 16
#define MFS_NAME_MAX 32
#define MFS_PATH_MAX 128
#define MFS_ROOT_INODE 1

/*
 * The bytes of the header of a version 1 or 2 volume that its checksum
 * covers. The header of a version 3 volume is longer and its checksum
 * covers all of it but the checksum itself (ADR 0038), so a reader of an
 * old volume has to know where the old span ends.
 */
#define MFS_HEADER_CRC_SPAN 48u

/* The flags of an inode. */
#define MFS_INODE_USED 0x01u
#define MFS_INODE_DIR 0x02u
/*
 * A write that a close has not published yet (ADR 0047). The flag is set on
 * the first write of an object and taken off by the close, in one journaled
 * transaction with the size and the map: a record the mount finds pending
 * is the draft of a file that a cut interrupted, and the mount removes it
 * instead of presenting half of the write.
 */
#define MFS_INODE_PENDING 0x04u

/* The bits of a record that say what the object is, not what may be done to it. */
#define MFS_INODE_TYPE_MASK (MFS_INODE_USED | MFS_INODE_DIR)

/*
 * The mode and the owner of an object are packed into the upper bits of
 * the flags of its record (ADR 0005). The format of the volume has no
 * field of its own for them, and a volume of 0.3.x has to keep mounting,
 * so the two low bits keep their meaning and the rest of the word holds
 * the numbers. The masks below are the masks of the values, not of the
 * fields: a value is moved by the shift before it is put into the flags.
 */
#define MFS_MODE_SHIFT 8
#define MFS_MODE_BITS 9
#define MFS_MODE_MASK 0x1FFu /* rwx for the user, the group and the rest */

#define MFS_OWNER_SHIFT 17
#define MFS_OWNER_BITS 15
#define MFS_OWNER_MASK 0x7FFFu /* a uid */

_Static_assert(MFS_MODE_SHIFT + MFS_MODE_BITS <= MFS_OWNER_SHIFT, "the mode runs into the owner");
_Static_assert(MFS_OWNER_SHIFT + MFS_OWNER_BITS <= 32, "the owner does not fit into the flags");
_Static_assert(MFS_MODE_BITS == 9 && MFS_OWNER_BITS == 15,
               "the design of ADR 0005 says 9 and 15 bits");

/* What a new file and a new directory are given, as in Linux. */
#define MFS_MODE_DEFAULT 0644u
#define MFS_MODE_DIR_DEFAULT 0755u

/*
 * A zero in the mode bits is not a mode: the records of a volume of 0.3.x
 * have no modes at all, and mfs_inode_mode() reads such a record as the
 * mode of the design for its type - 0755 for a directory, 0644 for a
 * file. Nothing is rewritten to make that true: the volume keeps the
 * records it was written with.
 *
 * The price is that "chmod 000" cannot be expressed: the zero already
 * means "the record predates the modes", and mfs_chmod() refuses it
 * instead of storing a number that would not come back. This is a
 * conscious choice while the board has one user (ADR 0005).
 */

/* The errors of the filesystem. */
#define MFS_OK 0
#define MFS_ENOENT (-2)
#define MFS_EEXIST (-3)
#define MFS_ENOSPC (-4)
#define MFS_EIO (-5)
#define MFS_EINVAL (-6)
#define MFS_ENOTDIR (-7)
#define MFS_EISDIR (-8)
#define MFS_ENOTEMPTY (-9)
#define MFS_E2BIG (-10)
#define MFS_ENOTSUP (-11)
#define MFS_ENOMEM (-12)
#define MFS_EROFS (-13)

/* The flags of the open flags, they follow the POSIX ones. */
#define MFS_O_RDONLY 0x0000
#define MFS_O_WRONLY 0x0001
#define MFS_O_RDWR 0x0002
#define MFS_O_CREAT 0x0100
#define MFS_O_TRUNC 0x0200
#define MFS_O_APPEND 0x0400
/*
 * The open of a directory for reading its entries. Without it mfs_open()
 * answers MFS_EISDIR for a directory, the way it always did.
 */
#define MFS_O_DIRECTORY 0x0800

/* The header of the filesystem, it lives in the INFO section. */
struct mfs_superblock {
    k_u32_t magic;
    k_u32_t version;
    k_u32_t block_size;
    k_u32_t total_blocks;
    k_u32_t data_start;
    k_u32_t data_blocks;
    k_u32_t meta_start;
    k_u32_t meta_blocks;
    k_u32_t info_start;
    k_u32_t info_blocks;
    k_u32_t root_inode;
    k_u32_t features;
    /*
     * The first field of the header that a version 3 volume added, and the
     * only one of version 1 and 2 that the old checksum covers is the run
     * of bytes before it: the checksum of an old header is the checksum of
     * MFS_HEADER_CRC_SPAN bytes and never of the fields below, which an old
     * volume has not (ADR 0038).
     */
    k_u32_t crc; /* the checksum of the header, MFS_FEATURE_CRC */
    /*
     * The map of the free blocks and the table of the records of a version
     * 3 volume, where they are and how many records there are. The fields
     * are zero in a version 1 and 2 header, whose layout is computed from
     * the size of META the way it always was.
     */
    k_u32_t bitmap_blocks; /* the blocks of the map of the free blocks */
    k_u32_t inode_blocks;  /* the blocks of the table of the records */
    k_u32_t inode_size;    /* the bytes of one record */
    k_u32_t inode_records; /* the slots of the table, the record 0 included */
    /*
     * The journal of a version 4 volume (ADR 0047): where it starts, how many
     * blocks it takes and how many transactions of two blocks it holds. The
     * words are the `reserved` of a version 3 header, so a version 1, 2 and 3
     * volume keeps its zeros and the header keeps its 80 bytes.
     */
    k_u32_t journal_start;  /* the block of the header of the journal */
    k_u32_t journal_blocks; /* the blocks of the journal, the header included */
    k_u32_t journal_slots;  /* the transactions it holds, 2 blocks each */
};

/* One record of the table of the inodes, as the rest of the system reads it. */
struct mfs_inode {
    k_u32_t flags;       /* MFS_INODE_* */
    k_u32_t first_block; /* the first block of the data */
    k_u32_t size;        /* the size of the data in bytes */
    k_u32_t entries;     /* the number of the entries of a directory */
    /*
     * The moments of the last change of the data and of the record, in the
     * seconds of Unix. A volume of version 1 has no room for them, and the
     * reader answers zero, which means "unknown" (ADR 0013).
     */
    k_u64_t mtime; /* the last change of the content */
    k_u64_t ctime; /* the last change of the record, the mode or the owner */
    /*
     * The group of the object (ADR 0038). The owner is the fifteen bits of
     * the flags the record always had; the group needed a word of its own,
     * and version 3 gave every record one. A volume of version 1 or 2 has
     * no group and the reader answers zero, which is the group of root in
     * this system (ADR 0005).
     */
    k_u32_t group;
};

/*
 * The record of a version 3 volume, exactly as it lies on the medium: the
 * record of the memory with a byte of room and a checksum of its own.
 *
 * The checksum is CRC32 of the first sixty bytes of the record: the record
 * is 64 bytes and a block holds sixteen of them, so a record never crosses
 * the border of a block, and a record that a power cut left half written is
 * told from a whole one by the check of the volume (ADR 0038). The padding
 * is zero and belongs to the checksum, so a writer that writes the structure
 * whole zeroes it.
 */
struct mfs_inode_record {
    k_u32_t flags;
    k_u32_t first_block;
    k_u32_t size;
    k_u32_t entries;
    k_u64_t mtime;
    k_u64_t ctime;
    k_u32_t group;
    k_u32_t reserved;
    k_u8_t pad[20];
    k_u32_t crc;
};

/*
 * The header of an entry of a directory. The name follows the header
 * directly, it is not zero terminated on the volume.
 */
struct mfs_dirent_header {
    k_u32_t inode;
    k_u16_t name_len;
    k_u8_t type; /* the flags of the inode */
    k_u8_t reserved;
};

/*
 * The journal of a version 4 volume (ADR 0047). The header is the first
 * block of the journal; every transaction of the journal is two blocks: a
 * slot header with the block it belongs to and the checksum of its image,
 * and the image itself. The images are block images, never bytes of a file.
 */
#define MFS_JOURNAL_MAGIC 0x4A53464Du /* "MFSJ" */
#define MFS_JOURNAL_VERSION 1u
#define MFS_JOURNAL_STATE_EMPTY 0u     /* nothing to replay */
#define MFS_JOURNAL_STATE_COMMITTED 1u /* every slot is the truth */
/* The slots a transaction may need beyond one per block of the map. */
#define MFS_JOURNAL_EXTRA_SLOTS 16u

struct mfs_journal_header {
    k_u32_t magic;
    k_u32_t version;
    k_u32_t sequence; /* the number of the transaction */
    k_u32_t state;    /* MFS_JOURNAL_STATE_* */
    k_u32_t slots;    /* the slots of the transaction */
    k_u32_t map_crc;  /* CRC32 of the slot headers, in order */
    k_u32_t crc;      /* CRC32 of the six words above */
};

struct mfs_journal_slot {
    k_u32_t home;     /* the block of the volume the image belongs to */
    k_u32_t sequence; /* the transaction of the slot */
    k_u32_t crc;      /* CRC32 of the image */
    k_u32_t reserved; /* zero */
};

/*
 * The layout of these structures is the layout of the volume: the fields
 * are whole words and the records have the same size on every processor
 * the system runs on. A change of one of them is a change of the format
 * of the volume, and the checks below make it a conscious one.
 */
_Static_assert(sizeof(struct mfs_superblock) == 80, "the header of the volume changed");
_Static_assert(sizeof(struct mfs_inode) == 40, "a record of the table of the inodes changed");
_Static_assert(MFS_INODE_SIZE_TIME == 32, "the record of a version 2 volume changed");
_Static_assert(MFS_INODE_SIZE_LEGACY == 16, "the record of a legacy volume changed");
_Static_assert(MFS_INODE_SIZE == sizeof(struct mfs_inode_record),
               "the record of a version 3 volume changed");
_Static_assert(sizeof(struct mfs_dirent_header) == 8, "an entry of a directory changed");
_Static_assert(sizeof(struct mfs_journal_header) == 28, "the header of the journal changed");
_Static_assert(sizeof(struct mfs_journal_slot) == 16, "a slot of the journal changed");
/*
 * The structures that are copied into a block and checksummed whole have no
 * byte that the format does not name: a padding word would be written to the
 * medium as the garbage of a stack frame and the checksum would cover it
 * (ADR 0047, the valgrind pass of the suite). The asserts are the promise
 * that a field added later is either covered or the format changes on
 * purpose.
 */
_Static_assert(offsetof(struct mfs_superblock, journal_slots) + sizeof(k_u32_t) ==
                   sizeof(struct mfs_superblock),
               "the header of the volume has padding");
_Static_assert(offsetof(struct mfs_journal_header, crc) + sizeof(k_u32_t) ==
                   sizeof(struct mfs_journal_header),
               "the header of the journal has padding");
_Static_assert(offsetof(struct mfs_journal_slot, reserved) + sizeof(k_u32_t) ==
                   sizeof(struct mfs_journal_slot),
               "a slot of the journal has padding");
/* The fields of the memory and of the medium are the same, in the same place. */
_Static_assert(offsetof(struct mfs_inode, group) == offsetof(struct mfs_inode_record, group),
               "the group of a record moved");
_Static_assert(MFS_INODE_SIZE % MFS_BLOCK_SIZE == 0 || MFS_BLOCK_SIZE % MFS_INODE_SIZE == 0,
               "a record crosses the border of a block");

/*
 * One entry of a directory, as the caller sees it. The type is the low
 * two bits of the flags of the object, the mode and the owner are the
 * same numbers the inode carries: a listing needs no second lookup.
 */
struct mfs_dirent {
    k_u32_t inode;
    k_u16_t name_len;
    k_u8_t type;
    k_u8_t reserved;
    k_u32_t size;  /* the size of the object in bytes */
    k_u32_t mode;  /* MFS_MODE_* of the object */
    k_u32_t owner; /* the uid of the object */
    k_u32_t group; /* the gid of the object, 0 on a volume without one */
    char name[MFS_NAME_MAX + 1];
};

/*
 * An open file.
 *
 * The chain of a file is a list: the only way to its n-th block is the walk
 * through the n blocks before it, and every step reads the header of a block
 * of the device. A read that starts the walk at the head for every block
 * costs the square of the blocks of the file, which a program of a megabyte
 * feels as seconds of a start. The descriptor therefore keeps the block that
 * it used last (`chain_block`) and the index of that block (`chain_index`):
 * a read after it walks forward from there, one step per block, and only a
 * seek back to an earlier block starts at the head again. The cursor
 * describes the chain of the open file, not the volume, and it is dropped
 * whenever the chain the descriptor works with changes its head. The
 * filesystem keeps no table of the open files (see mfs_unmount()), so a
 * chain that is changed under an open descriptor - a name removed or
 * replaced while its file is still open - is outside the contract, as it
 * was before the cursor existed.
 */
struct mfs_file {
    k_u32_t inode;
    k_u32_t first_block; /* the first block of the chain of the file */
    k_u32_t size;
    k_u32_t offset;
    int flags;
    bool dirty;
    bool chain_valid;    /* chain_block is a block of this chain */
    k_u32_t chain_block; /* the block of the chain the cursor names */
    k_u32_t chain_index; /* the index of that block from the head, 0 based */
    /*
     * The number of the blocks of the chain, once the descriptor knows it.
     * The open does not walk the chain: the first write counts it and the
     * growth keeps the number, so a file written in many small calls pays
     * one walk and not one per call - the write side of the cursor above.
     */
    k_u32_t chain_blocks;
    bool chain_blocks_valid;
    /*
     * The tail of the chain, as the append phase of a write left it. It is
     * not the cursor above: a write grows the chain to the end of the call
     * and then writes the bytes from the position of the descriptor, which
     * is in front of the tail. One cursor cannot be both, and a write that
     * made the position cursor follow the growth walked the chain from the
     * head for every call - the square of the size of the file, again.
     */
    bool grow_valid;    /* grow_block is the tail of this chain */
    k_u32_t grow_block; /* the block the last append left at the tail */
    k_u32_t grow_index; /* the index of that block from the head, 0 based */
    /*
     * The number of the growth of the table of the records (ADR 0038) the
     * descriptor was made in. A growth moves blocks of the chains into the
     * free space below the data section, so the block a cursor names may be
     * a block that is not the chain's any more: a descriptor of a volume
     * that grew reads its record again and walks from its head, and the
     * chain itself is whole on the medium all along.
     */
    k_u32_t generation;
    /*
     * The record is pending on the medium: the descriptor of a write marked
     * it, and the close publishes the file (ADR 0047). A descriptor that is
     * not for writing never sets it, so a read-only open of a file that a
     * crash left pending publishes nothing.
     */
    bool pending;
    /*
     * The file is a draft that was never published: a newly created file
     * before its first close or fsync. A published file that is written to
     * again becomes dirty but is not a draft - a crash keeps the file with
     * its last published inode, not discards it (SQLite hot journal).
     */
    bool draft;
};

/* The information about the filesystem. */
struct mfs_info {
    k_u32_t total_blocks;
    k_u32_t data_blocks;
    k_u32_t data_free;
    k_u32_t meta_blocks;
    k_u32_t inodes_total;
    k_u32_t inodes_used;
    k_u32_t inodes_free;
    k_u32_t block_size;
    k_u32_t open_files;
};

/* The room for the first problem that mfs_check() finds. */
#define MFS_CHECK_MESSAGE_MAX 96

/*
 * What mfs_check() found. The counters describe the volume as it is on the
 * device: the files and the directories that are in use, the data blocks
 * that the objects own and the blocks that the map of the free blocks
 * leaves for them.
 */
struct mfs_check_report {
    k_u32_t files;
    k_u32_t directories;
    k_u32_t free_blocks;
    k_u32_t used_blocks;
    k_u32_t data_blocks;
    k_u32_t errors;  /* the number of the problems, 0 for a sound volume */
    k_u32_t fixed;   /* the repairs that mfs_repair() applied, 0 for a check */
    k_u32_t unfixed; /* the problems left after the repair pass */
    /*
     * The blocks the journal of the mount restored before this check ran
     * (ADR 0047). The mount replays it, so the number is 0 on a volume that
     * was unmounted cleanly, and it is the count of the images of the last
     * committed transaction after a cut.
     */
    k_u32_t journal_replayed;
    /* The first problem in English, an empty string for a sound volume. */
    char first[MFS_CHECK_MESSAGE_MAX];
};

/*
 * Prepare a volume: the layout is computed, the bitmap and the table of
 * the inodes are created and the root directory is made.
 *
 * The volume is written in the format of MFS_VERSION (ADR 0038). The table
 * of the records holds `max_records` records and a reserve of a quarter of
 * them (64 at the least): META is the map of the free blocks and that
 * table, and nothing more, so a volume of any size walks a table of a few
 * kilobytes and not a share of itself. A table that runs full grows through
 * the blocks of the data section (see mfs_private.h).
 *
 * The device has to speak in the blocks of the filesystem: a sector of
 * another size is refused, because the layout of the volume is written in
 * blocks of MFS_BLOCK_SIZE and a device that reads more or less than that
 * would silently hand out the wrong bytes.
 */
int mfs_format(const struct k_blockdev *dev, k_u32_t max_records);

/*
 * Prepare a volume in the format the flags ask for. `MFS_FORMAT_JOURNAL`
 * makes a version 4 volume, which is the version 3 layout with the journal
 * of ADR 0047 in META; without the flag the call is mfs_format() and writes
 * version 3, the format of 1.8. A version 4 volume is what the image of the
 * machine is built with; a host that does not ask keeps the older volume.
 */
int mfs_format_ex(const struct k_blockdev *dev, k_u32_t max_records, k_u32_t flags);

/* Mount a volume. The header is read and checked. */
int mfs_mount(const struct k_blockdev *dev);

/* Unmount the volume. */
/*
 * Forget the volume. What was written reaches the flash first, so the
 * volume is the same when it is mounted again. Every file that was opened
 * has to be closed before this is called: the filesystem keeps no table
 * of the open files.
 */
void mfs_unmount(void);

/*
 * Bring the changes to the device: the map of the free blocks and
 * everything that is waiting in the buffer of the device. Every operation
 * that takes or gives back blocks has to end with it, otherwise a restart
 * of the board gives the same block to two objects.
 */
int mfs_sync(void);

/*
 * Bring the data and the metadata of an open file to the medium. A power cut
 * after the call returns MFS_OK keeps the bytes the file had at the call; the
 * same guarantee as the close of the file, but the descriptor stays open.
 * A device that cannot flush its volatile cache answers MFS_ENOTSUP.
 */
int mfs_fsync(struct mfs_file *file);

bool mfs_is_mounted(void);

/* The information about the mounted volume. */
int mfs_get_info(struct mfs_info *out);

/*
 * Check the mounted volume. Nothing is written, repaired or reformatted:
 * the header, the table of the inodes, the entries of the directories and
 * the map of the free blocks are only read, and the volume stays the way
 * it was.
 *
 * The header of the volume is read again from the device, since the copy
 * in the memory is the one of the mount; the table of the inodes is then
 * walked record by record, every chain of the data blocks is followed and
 * the tree of the directories is walked from the root, with a limit on the
 * depth, so that a loop in the tree is found instead of followed.
 *
 * Returns MFS_OK when the check ran to the end: report->errors is 0 for a
 * sound volume and greater than 0 for a damaged one, with the first
 * problem in report->first. A volume that is damaged is still reported
 * this way, because the call itself did its work; the error code of the
 * call speaks about the call. MFS_EINVAL means that there is no mounted
 * volume or no report. MFS_EIO means that the device failed to read a
 * block: the check stops there, the counters are partial and the block is
 * the first problem.
 */
int mfs_check(struct mfs_check_report *report);

/*
 * Check the mounted volume and repair the damage that the format itself
 * explains. The volume is walked exactly as mfs_check() walks it and the
 * report is about the volume after the pass, not about the plan; fixed says
 * how many changes were made.
 *
 * A repair is a reader of the medium first: each change has to be proven by
 * what the medium says, and a question the medium cannot answer is left for
 * a person and counted in unfixed. The rules:
 *
 *   - a data block marked used that no object holds goes back to the free
 *     map; a block an object holds that the map calls free is taken again
 *     (the opposite would give it to the next writer and lose the object);
 *   - an entry of a directory that names a record outside the table or a
 *     free record is removed, and an entry whose record disagrees with it
 *     about the type takes the type of the record; a name that holds a slash,
 *     the later of two equal names and the later of two entries of one
 *     directory that name one record are removed, because none of them can
 *     be reached through a path (this format has no second name of a file);
 *   - a chain that loops or leaves the data section is cut at the last good
 *     block, the second of two objects that name the same block gives it up
 *     (the first owner in the walk of the tree keeps it, the way FAT does),
 *     and a size that does not match its chain is put right: a chain shorter
 *     than the file cuts the size down, a chain longer than the file gives
 *     the tail back;
 *   - the counter of the entries of a directory is recomputed from its
 *     entries;
 *   - a record that no name reaches is a create or an unlink that stopped
 *     half way: it is freed, and so are its blocks, because nothing on the
 *     medium can give the name back;
 *   - a record of a version 3 volume whose checksum does not match is one
 *     that a power cut left half written: it was never committed, so it is
 *     read as a free record, its name is removed and its blocks go back to
 *     the map. Everything the volume held before that write is untouched:
 *     the record of a version 3 volume is the commit of the object, 64
 *     bytes that a block of the medium holds whole (ADR 0038). A volume of
 *     version 1 or 2 has no checksum per record and the rule is only the
 *     one of the record no name reaches;
 *   - a header that is damaged is not touched: the volume would be a
 *     different volume, and the mount would refuse it. The pass does not
 *     write a byte in that case.
 *
 * The files of a volume have no checksum, so a half-written *content* of a
 * file is not detected and not repaired: the repair promises a volume that
 * can be mounted and walked, not the data of a write a power cut
 * interrupted. A version 4 volume has a journal, and its mount replays the
 * committed transaction and discards the draft of a write that a close did
 * not publish before the check runs (ADR 0047); the repair here is the pass
 * of a volume whose journal is empty. (docs/debts.md).
 *
 * The header of the volume stores no count of the free blocks or the free
 * records; the counters of the report are computed from the table and the
 * map at every check, so there is no counter to put right outside the
 * entries of a directory.
 *
 * Like mfs_check(), MFS_EINVAL means no mounted volume or no report, and
 * MFS_EIO means that the device failed in a way that stopped the walk.
 */
int mfs_repair(struct mfs_check_report *report);

/* The operations on the files and the directories. */
int mfs_mkdir(const char *path);
int mfs_create(const char *path);
int mfs_open(const char *path, int flags, struct mfs_file *out);
/*
 * The next entries of a directory that was opened with MFS_O_DIRECTORY. The
 * position is the one of the open file: the call starts where the previous
 * one stopped, and the end of the directory is an empty answer. Anything
 * that is not a directory answers MFS_ENOTDIR.
 */
int mfs_readdir(struct mfs_file *file, struct mfs_dirent *out, k_size_t max, k_size_t *count);
int mfs_read(struct mfs_file *file, void *buf, k_size_t size);
int mfs_write(struct mfs_file *file, const void *buf, k_size_t size);
/*
 * Cut an open file to `size` bytes, the `ftruncate` of POSIX: the blocks of
 * the tail go back to the map, a larger size is filled with zeros, and the
 * position of the descriptor does not move. The descriptor has to be open
 * for writing; the size is a 32-bit number of the format, so a wider one is
 * MFS_E2BIG and a size the free blocks cannot hold is MFS_ENOSPC.
 */
int mfs_truncate(struct mfs_file *file, k_u64_t size);
int mfs_close(struct mfs_file *file);
int mfs_unlink(const char *path);
/*
 * Remove an empty directory. A file is MFS_ENOTDIR and a directory that
 * still holds an entry is MFS_ENOTEMPTY; unlink of a directory is
 * MFS_EISDIR, because the two names of POSIX are two different calls and a
 * program that meant one must not silently do the other.
 */
int mfs_rmdir(const char *path);
/*
 * Rename an object of the volume (ADR 0024 §5). A file moves to any
 * directory of the volume; a directory only keeps its name in its own
 * parent, because moving the tree below it is a walk this format does not
 * promise to finish (MFS_ENOTSUP). A name that is already there and is a
 * file is replaced, as rename of POSIX does; a name of a directory is
 * MFS_EISDIR, because the tree below it would be lost.
 *
 * The entry of the new name is written before the old one goes, so a
 * volume that loses the power in the middle has a name too many (which the
 * check reports) and never a name too few.
 */
int mfs_rename(const char *from, const char *to);
int mfs_stat(const char *path, struct mfs_inode *out, struct mfs_dirent *dirent);
/* The same information for an open file: the descriptor already names the
 * record, so the lookup of a path is not repeated. */
int mfs_fstat(struct mfs_file *file, struct mfs_inode *out, struct mfs_dirent *dirent);
int mfs_list(const char *path, struct mfs_dirent *out, k_size_t max);

/*
 * The mode, the owner and the group of an inode are read and written
 * through these, so that the callers - the shell, the syscalls, the check
 * of the access - never have to know where the numbers live. The mode is
 * refused outside the nine bits of the rwx triads and the owner outside the
 * fifteen bits of a uid, so that a number that does not fit can never spill
 * into the type. A mode of zero is refused too, see above: it means "the
 * record predates the modes".
 *
 * The group is a word of its own in the record of a version 3 volume
 * (ADR 0038). A volume of version 1 or 2 has no group and reads as zero,
 * and a write of a group to such a volume is MFS_ENOTSUP instead of a
 * number that would not come back. Nothing of the system calls mfs_chgrp
 * yet: the door of the VFS and the triad of the group in the check of the
 * access are the work of the release that gives the groups a meaning
 * (docs/debts.md); the storage is here so that a record does not lose the
 * group when it is rewritten.
 */
k_u32_t mfs_inode_mode(const struct mfs_inode *inode);
k_u32_t mfs_inode_owner(const struct mfs_inode *inode);
k_u32_t mfs_inode_group(const struct mfs_inode *inode);
int mfs_chmod(const char *path, k_u32_t mode);
int mfs_utime(const char *path, k_u64_t atime, k_u64_t mtime);
int mfs_futimens(struct mfs_file *file, k_u64_t atime, k_u64_t mtime);
int mfs_chown(const char *path, k_u32_t owner);
int mfs_chgrp(const char *path, k_u32_t group);

/* The name of an error, for the shell. */
const char *mfs_strerror(int error);

/*
 * The checksum of a record of a version 3 volume: CRC32 of the first sixty
 * bytes of the record. A tool that puts a record into the table by hand -
 * the builder of an image, a test that makes a damaged volume - writes this
 * number into the last word of the record; a record without it is read as
 * one that a power cut left half written (ADR 0038).
 */
k_u32_t mfs_record_crc(const void *record);

/*
 * The source of the moments of the records.
 *
 * The default is the wall clock of the kernel (ADR 0013). A tool that
 * builds an image sets one fixed moment instead: the same sources and the
 * same objects then give the same bytes, which is what a reproducible
 * image means. NULL gives the clock of the kernel back. The source is
 * asked for every stamp, so a caller that wants a moving time can keep the
 * default and a caller that wants one date does not have to touch the
 * records after they are written.
 */
typedef k_u64_t (*mfs_now_fn)(void);

void mfs_set_time_source(mfs_now_fn now);

#endif /* MICRO_OS_MFS_MFS_H */
