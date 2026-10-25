#pragma once

#include <stdint.h>
#include <LittleFS.h>
#include <SD.h>
#include <unordered_map>

extern bool SDcard_Ready;

namespace PhzConfig {
  using KEY = uint16_t;
  using VALUE = uint64_t;
  using ConfigMap = std::unordered_map<KEY, VALUE>;

  const char * const CONFIG_FILENAME = "GLOBALS.CFG";

#if defined(ARDUINO_TEENSY41) && defined(LFS_VERSION)
#define USE_XENOFS 1
#endif

  class XenoFS : public LittleFS_Program {
  public:
#ifdef USE_XENOFS
    bool begin(uint32_t size);
#endif
    uint32_t blockBytes() const { return config.block_size; }
#ifdef USE_XENOFS
  private:
    static uint32_t flash_base;
    static int flash_read(const struct lfs_config *c, lfs_block_t block,
                          lfs_off_t off, void *buf, lfs_size_t size);
    static int flash_prog(const struct lfs_config *c, lfs_block_t block,
                          lfs_off_t off, const void *buf, lfs_size_t size);
    static int flash_erase(const struct lfs_config *c, lfs_block_t block);
    static int flash_sync(const struct lfs_config *) { return 0; }
    void configure(uint32_t partition_bytes, uint32_t block_bytes);
    bool migrate(uint32_t src_base, uint32_t src_size, uint32_t src_block,
                 uint32_t dst_base, uint32_t dst_size);
#endif
  };

  extern XenoFS myfs;

  // Forward Decl
  void Init();
  void listFiles(FS &fs = myfs);
  bool load_config(const char* filename = CONFIG_FILENAME, FS &fs = myfs);
  bool save_config(const char* filename = CONFIG_FILENAME, FS &fs = myfs);
  void clear_config();

  void setValue(KEY key, VALUE value);
  bool getValue(KEY key, VALUE &value);
  void deleteKey(KEY key);

  void setData(KEY key, VALUE value);
  bool getData(KEY key, VALUE &value);
  void deleteData(KEY key);

  // Copy GLOBALS.CFG -> GLOBALS.BAK (called once per boot after a good
  // load, so a corrupt primary can be recovered instead of blocking boot
  // at the ConfirmReset prompt). Returns false on any I/O failure.
  bool backup_config(FS &srcfs = myfs);
  const char * const BACKUP_FILENAME = "GLOBALS.BAK";

  void printDirectory(FS &fs = myfs);
  void printDirectory(File dir, int numSpaces);
  void printSpaces(int num);
  void eraseFiles(FS &fs = myfs);

}
