#pragma once
#include <cstddef>

namespace QsoAdif {
enum Field { Call, Date, Time, Band, Freq, Mode, Sent, Received, Station, Comment, Pota, Sota, Count };
constexpr size_t ValueSize = 65;
constexpr size_t RecordSize = 512;
struct Record { char value[Count][ValueSize]{}; };
inline constexpr const char *Labels[] = {
  "CALL", "QSO_DATE", "TIME_ON", "BAND", "FREQ", "MODE",
  "RST_SENT", "RST_RCVD", "STATION_CALLSIGN", "COMMENT", "MY_POTA_REF", "MY_SOTA_REF"
};
inline constexpr char Header[] = "IW1RMM CW ENCODER\n<ADIF_VER:5>3.1.7 <PROGRAMID:6>IW1RMM <EOH>\n";
const char *validate(Record &qso);
unsigned reportLength(const char *mode);
size_t encode(const Record &qso, char (&out)[RecordSize]);
bool decodeForm(const char *body, Record &out);
bool readField(const char *line, Field field, char *out, size_t capacity);
}
