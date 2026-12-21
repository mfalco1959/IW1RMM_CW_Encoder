#pragma once
#include "QsoAdif.h"
#include <cstdio>
#include <cstdint>

namespace Storage760 {
inline constexpr size_t LogIdSize = 264;
inline constexpr size_t LogPathSize = LogIdSize + 4;
inline constexpr size_t Chunk = 512;
inline constexpr size_t MaxUpload = 65536;
inline constexpr size_t MaxPlay = 1024;
enum class Access { Ready, Absent, Busy };
Access begin();
void end();
bool usableName(const char *name);
void defaults(QsoAdif::Record &record);
inline constexpr char Duplicate[] = "Duplicato esatto: QSO non scritto";
inline constexpr char Prior[] = "QSO precedente oggi sulla stessa banda e modo";
struct LogStatus { char id[LogIdSize]{}; unsigned count = 0; bool missing = false; };
uint32_t logRevision();
void status(LogStatus &out, bool verify = true);
bool logPath(const char *id, char (&path)[LogPathSize]);
bool existingLog(const char *id, char (&path)[LogPathSize]);
bool listLogs(unsigned skip, char *out, size_t capacity, unsigned &next);
const char *newLog(const char *base);
const char *openLog(const char *id);
const char *closeLog(const char *expected);
const char *deleteLog(const char *id);
const char *save(QsoAdif::Record &record, bool confirmPrior, const char *expected);
bool page(const char *id, unsigned index, unsigned &total, char (&record)[QsoAdif::RecordSize]);
long committedSize(int fd);
}
