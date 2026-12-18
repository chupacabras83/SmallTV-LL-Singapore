// SmallTV-Ultra custom firmware (standalone).
// - Boots, joins the Wi-Fi from secrets.h or one entered on the phone setup page; shows wifi/IP:port on screen
// - Only if no Wi-Fi can be joined: opens AP "SmallTV-Setup" + captive page + on-screen instructions
// - Flip clock (separate digit cards that flip), date, Hijri date, MUIS logo
// - NEXT prayer + live countdown + range of the current period (Shafi'i): Subuh, Syuruk/Dhuha, Zohor, Asar, Maghrib, Isyak, Witr, Tahajjud
// - MUIS times fetched by the device itself from data.gov.sg for 8 days (yesterday..+6), cached in flash; countdown keeps running offline
// - Optional: radio "now playing" banner from a PC bridge (only shown when the bridge is reachable)
// - Web OTA at /update so stock firmware can always be flashed back
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WiFiMulti.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266httpUpdate.h>
#include <ESP8266mDNS.h>
#include <WiFiClientSecure.h>
#include <DNSServer.h>
#include <EEPROM.h>
#include <base64.h>
#include <libb64/cdecode.h>
#include <bearssl/bearssl_rsa.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <time.h>
#ifdef PUBLIC_BUILD
#include "secrets.example.h"   // public release: no built-in networks
#else
#include "secrets.h"      // Wi-Fi, speaker (copy secrets.example.h -> secrets.h)
#endif

#ifndef FW_VERSION
#define FW_VERSION 30
#endif
//      // bump on every release; boxes update themselves when releases/version.txt on GitHub is higher
#define UPDATE_BASE "https://raw.githubusercontent.com/chupacabras83/SmallTV-LL-Singapore/main/releases/"
#define BL_PIN 5          // backlight, active LOW on SmallTV
#define MUIS_URL "https://data.gov.sg/api/action/datastore_search?resource_id=d_a6a206cba471fe04b62dd886ef5eaf22&limit=1&fields=Date,Subuh,Syuruk,Zohor,Asar,Maghrib,Isyak&filters="
#define DHUHA_AFTER_SYURUK 28     // minutes after sunrise when Dhuha begins (approximation, MUIS does not publish it)
#define DHUHA_BEFORE_ZOHOR 10     // Dhuha ends this many minutes before Zohor (istiwa')
#define HIJRI_ADJ_DAYS 0          // tabular calendar vs MUIS announced date (17 Dec 2026 = 7 Rejab 1448 matches with 0)

TFT_eSPI tft;
ESP8266WebServer web(80);
ESP8266HTTPUpdateServer updater;
ESP8266WiFiMulti wifiMulti;
DNSServer dns;

static const char* NAMES[6] = {"Subuh", "Syuruk", "Zohor", "Asar", "Maghrib", "Isyak"};
String radioLine;
bool apOn = false;
uint32_t lastWifiTry = 0, lastDraw = 0, lastRadioFetch = 0, lastMuisTry = 0;
int lastDay = -1, lastSec = -1, radioFails = 0;
String lastStrip = "\x01", rowAKey = "\x01", rowCKey = "\x01";
bool invOn = true, muisFail = false, fullRedraw = true;
int bright = 85;          // %

// ---- persistent store (EEPROM) ----
struct Day { int32_t key; int16_t p[6]; };
struct Store { uint32_t magic; char ssid[33]; char pass[65]; Day days[8]; uint8_t castActive; int8_t origVol; uint32_t castStart; int32_t lastTrig; } st;
#define MAGIC 0x57A11004
void loadStore() { EEPROM.begin(1024); EEPROM.get(0, st); if (st.magic != MAGIC) { memset(&st, 0, sizeof st); st.magic = MAGIC; } }
void saveStore() { EEPROM.put(0, st); EEPROM.commit(); }

// ---- country / calculation method. Singapore uses the official MUIS data; every other country uses the Aladhan API ----
// Name|Capital city|Aladhan method|Asr school (0 Shafi'i/Jumhur, 1 Hanafi)|POSIX timezone|ISO code
static const char CT[] PROGMEM =
"Singapore|Singapore|11|0|<+08>-8|MUIS|hRW--lW|S\n" "Malaysia|Kuala Lumpur|17|0|<+08>-8|JAKIM|BRWB-lY|S\n" "Brunei|Bandar Seri Begawan|17|0|<+08>-8|MORA|SY---oR|S\n"
"Indonesia|Jakarta|20|0|<+07>-7|KEMENAG|hRW---|S\n" "Thailand|Bangkok|3|0|<+07>-7|CICOT|QRWB--|S\n" "Philippines|Manila|3|0|PST-8|NCMF|hBR--tWdY|S\n"
"Pakistan|Islamabad|1|1|PKT-5|UISK|SG----wWcW|H\n" "India|New Delhi|1|1|IST-5:30|CWC|HOWG-dB|H\n" "Bangladesh|Dhaka|1|1|<+06>-6|IFB|SG----oR|H\n"
"Sri Lanka|Colombo|1|0|<+0530>-5:30|MMRCA|VGOM--|S\n" "Maldives|Male|3|0|<+05>-5|MIA|SR----rGcW|S\n" "Afghanistan|Kabul|1|1|<+0430>-4:30|MORA|VKRG-dW|H\n"
"Iran|Tehran|7|0|<+0330>-3:30|UTIGP|HGWR-dR|J\n" "Iraq|Baghdad|3|0|<+03>-3|MWL|HRWK--|S\n" "Saudi Arabia|Makkah|4|0|<+03>-3|UAQ|SG----bW|S\n"
"United Arab Emirates|Dubai|16|0|<+04>-4|GAIAE|ERGWK-|S\n" "Qatar|Doha|10|0|<+03>-3|MOEIA|SM----wW|S\n" "Kuwait|Kuwait City|9|0|<+03>-3|MAWQAF|HGWR-tK|S\n"
"Bahrain|Manama|8|0|<+03>-3|SCIA|SR----wW|S\n" "Oman|Muscat|8|0|<+04>-4|MARA|ERWRG-|S\n" "Yemen|Sanaa|8|0|<+03>-3|MWL|HRWK--|S\n"
"Jordan|Amman|23|0|<+03>-3|MOAWQ|HKWG-tR|S\n" "Lebanon|Beirut|3|0|EET-2EEST,M3.5.0/0,M10.5.0/0|MWL|ZRWR--dG|S\n" "Syria|Damascus|3|0|<+03>-3|MWL|HRWK--|S\n"
"Egypt|Cairo|5|0|EET-2EEST,M4.5.5/0,M10.5.4/24|EGAS|HRWK-dY|S\n" "Libya|Tripoli|3|0|EET-2|MWL|ZRKG-cW|M\n" "Tunisia|Tunis|18|0|CET-1|MRA|SR----oWcR|M\n"
"Algeria|Algiers|19|0|CET-1|MARA|VGW---cR|M\n" "Morocco|Rabat|21|0|<+01>-1|MHAI|SR----dG|M\n" "Sudan|Khartoum|5|0|CAT-2|EGAS|HRWK-tG|M\n"
"Turkey|Ankara|13|0|<+03>-3|DIYANET|SR----cW|H\n" "Russia|Moscow|14|0|MSK-3|DUM|HWBR--|H\n" "Kazakhstan|Astana|3|1|<+05>-5|DUMK|SL----dY|H\n"
"Uzbekistan|Tashkent|3|1|<+05>-5|MWL|HLWG--|H\n" "United Kingdom|London|3|0|GMT0BST,M3.5.0/1,M10.5.0|MWL|SB----J|S\n" "France|Paris|12|0|CET-1CEST,M3.5.0,M10.5.0/3|UOIF|VBWR--|S\n"
"Germany|Berlin|3|0|CET-1CEST,M3.5.0,M10.5.0/3|MWL|HKRY--|S\n" "Netherlands|Amsterdam|3|0|CET-1CEST,M3.5.0,M10.5.0/3|MWL|HRWB--|S\n" "Belgium|Brussels|3|0|CET-1CEST,M3.5.0,M10.5.0/3|MWL|VKYR--|S\n"
"Spain|Madrid|3|0|CET-1CEST,M3.5.0,M10.5.0/3|MWL|ZRYR--|S\n" "Italy|Rome|3|0|CET-1CEST,M3.5.0,M10.5.0/3|MWL|VGWR--|S\n" "Portugal|Lisbon|22|0|WET0WEST,M3.5.0/1,M10.5.0|CIL|VGRR--dY|S\n"
"United States|Washington|2|0|EST5EDT,M3.2.0,M11.1.0|ISNA|BRWB--|S\n" "Canada|Ottawa|2|0|EST5EDT,M3.2.0,M11.1.0|ISNA|ZRWR--dR|S\n" "Australia|Canberra|3|0|AEST-10AEDT,M10.1.0,M4.1.0/3|MWL|SB----jWdW|S\n"
"New Zealand|Wellington|3|0|NZST-12NZDT,M9.5.0,M4.1.0/3|MWL|SB----jWdR|S\n" "South Africa|Pretoria|3|0|SAST-2|MWL|HRGB--|S\n" "Nigeria|Abuja|3|0|WAT-1|MWL|VGWG--|M\n"
"Kenya|Nairobi|3|0|EAT-3|MWL|HKRG--|S\n" "Senegal|Dakar|3|0|GMT0|MWL|VGYR--dG|M\n";
struct Cfg { uint32_t magic; uint8_t ctry, method; char city[28]; char tz[44]; struct OldSpk { char ip[16]; uint8_t on, act; int8_t vol; } sp[4]; uint32_t lastUpd; uint8_t jum; char prof; } cfg;     // stored at EEPROM offset 300 (separate from Store, nothing is wiped)
#define CFG_MAGIC 0xC0FFEE04
// ---- speakers: up to 4 Cast speakers, found by mDNS on the same Wi-Fi. Azan plays on every enabled one ----
#define SPK_MAX 24                                                // speakers remembered (flash/heap/time make truly unlimited impractical)
struct SpkCfg { char ip[16]; uint8_t on, act; int8_t vol; };
SpkCfg spx[SPK_MAX]; uint32_t spxMagic;                           // own EEPROM block at 512, so the main settings keep their layout
char spkName[SPK_MAX][26]; bool spkVideo[SPK_MAX];                           // RAM only, filled by discovery
const char* spkIp() { for (int k = 0; k < SPK_MAX; k++) if (spx[k].ip[0] && spx[k].on) return spx[k].ip; return SPEAKER_IP; }   // first enabled speaker (manual /cast/* tests)
int jumOff() { return (cfg.jum >= 1 && cfg.jum <= 120) ? cfg.jum : 30; }   // Friday prayer: minutes after Zohor (not Singapore)
int spkFind(const char* ip) { for (int k = 0; k < SPK_MAX; k++) if (!strcmp(spx[k].ip, ip)) return k; return -1; }
bool anySpk() { for (int k = 0; k < SPK_MAX; k++) if (spx[k].ip[0] && spx[k].on) return true; return strlen(SPEAKER_IP) > 0; }
static_assert(sizeof(Store) <= 300, "Store overlaps Cfg");
struct Ct { char name[24], city[28], tz[44], abbr[8], flag[16]; uint8_t method, school; char prof; } ct;       // active country settings
char profile() { return (cfg.prof == 'S' || cfg.prof == 'H' || cfg.prof == 'M' || cfg.prof == 'J') ? cfg.prof : ct.prof; }
bool ctLine(int idx, char* out, size_t n) {
  const char* p = CT; int i = 0;
  while (i < idx) { char c = pgm_read_byte(p++); if (!c) return false; if (c == '\n') i++; }
  size_t k = 0; char c; while ((c = pgm_read_byte(p++)) && c != '\n' && k + 1 < n) out[k++] = c;
  out[k] = 0; return k > 0;
}
void loadCfg() { EEPROM.get(300, cfg); if (cfg.magic != CFG_MAGIC) { memset(&cfg, 0, sizeof cfg); cfg.magic = CFG_MAGIC; cfg.method = 255; }
  EEPROM.get(512, spxMagic);
  if (spxMagic == 0x5EA4E001) EEPROM.get(516, spx);
  else { memset(spx, 0, sizeof spx); for (int k = 0; k < 4; k++) { memcpy(spx[k].ip, cfg.sp[k].ip, 16); spx[k].on = cfg.sp[k].on; spx[k].vol = cfg.sp[k].vol; } }   // migrate the old 4-speaker list
}
void saveCfg() { spxMagic = 0x5EA4E001; EEPROM.put(300, cfg); EEPROM.put(512, spxMagic); EEPROM.put(516, spx); EEPROM.commit(); }
void ctLoad() {
  char ln[128]; if (!ctLine(cfg.ctry, ln, sizeof ln)) { cfg.ctry = 0; ctLine(0, ln, sizeof ln); }
  char* f[8]; int nf = 0; f[nf++] = ln; for (char* q = ln; *q && nf < 8; q++) if (*q == '|') { *q = 0; f[nf++] = q + 1; }
  while (nf < 8) f[nf++] = (char*)"";
  strlcpy(ct.name, f[0], sizeof ct.name); strlcpy(ct.city, cfg.city[0] ? cfg.city : f[1], sizeof ct.city);
  ct.method = cfg.method != 255 ? cfg.method : atoi(f[2]); ct.school = atoi(f[3]);
  strlcpy(ct.tz, cfg.tz[0] ? cfg.tz : f[4], sizeof ct.tz); strlcpy(ct.abbr, f[5], sizeof ct.abbr); strlcpy(ct.flag, f[6], sizeof ct.flag); ct.prof = f[7][0] ? f[7][0] : 'S';
}

const uint16_t C_BG = 0x0000, C_TXT = 0xFFFF, C_YEL = 0xFFE0, C_LIME = 0x87E0, C_CYAN = 0x07FF, C_RED = 0xF800,
               C_GRN = 0x052A /* MUIS green #00A751 */, C_DIM = 0x4208, C_DKGRN = 0x0283, C_NAVY = 0x0089, C_REDB = 0xF9A6,
               C_GOLDF = 0xABA2, C_GOLDB = 0xDD25, C_GRNF = 0x33E6, C_GRNB = 0x5DEB, C_CHIP = 0x2325, C_BLUEF = 0x33F9, C_BLUEB = 0x7DBE,
               C_DATE = 0xFEE0, C_CLK = 0xEFFF, C_LBL = 0xEF5D, C_NAME = 0xDFFB;
const uint16_t C_GOLD = 0xFE60, C_BRN = 0x38E0, C_BRNB = 0x9340, C_GF = 0x0285, C_GFB = 0x04A9, C_PILL = 0x054A, C_LGRN = 0xA7E5,
               C_BF = 0x000D, C_BFB = 0x32DB, C_WIFIOFF = 0x5DDF;

// ---- Hijri (tabular/Kuwaiti algorithm + calibration; MUIS sets month starts by moon sighting so +-1 day is possible) ----
static const char* HM[12] = {"Muharram","Safar","Rabiulawal","Rabiulakhir","Jamadilawal","Jamadilakhir","Rejab","Syaaban","Ramadan","Syawal","Zulkaedah","Zulhijjah"};
void hijri(int y, int m, int d, int &hy, int &hm, int &hd) {
  d += HIJRI_ADJ_DAYS;
  long jd = (1461L * (y + 4800 + (m - 14) / 12)) / 4 + (367L * (m - 2 - 12 * ((m - 14) / 12))) / 12
          - (3L * ((y + 4900 + (m - 14) / 12) / 100)) / 4 + d - 32075L;
  long l = jd - 1948440L + 10632L;
  long n = (l - 1) / 10631L;
  l = l - 10631L * n + 354;
  long j = ((10985 - l) / 5316) * ((50 * l) / 17719) + (l / 5670) * ((43 * l) / 15238);
  l = l - ((30 - j) / 15) * ((17719 * j) / 50) - (j / 16) * ((15238 * j) / 43) + 29;
  hm = (24 * l) / 709; hd = l - (709 * hm) / 24; hy = 30 * n + j - 30;
}

void setBacklight(int pct) {
  bright = constrain(pct, 0, 100);
  analogWriteRange(100);
  analogWrite(BL_PIN, 100 - bright);   // active low
}

int dayKey(struct tm* t) { return (t->tm_year + 1900) * 10000 + (t->tm_mon + 1) * 100 + t->tm_mday; }
int dayKeyOff(time_t now, int off) { time_t tt = now + (time_t)off * 86400; struct tm x; localtime_r(&tt, &x); return dayKey(&x); }
long dayNum(int key) { return (long)(key / 10000) * 372 + (long)((key / 100) % 100) * 31 + key % 100; }

void bstr(const String& s, int x, int y, int font, uint8_t datum, uint16_t fg) {   // bold = draw twice, 1px apart
  tft.setTextDatum(datum); tft.setTextColor(fg);
  tft.drawString(s, x, y, font); tft.drawString(s, x + 1, y, font);
}

// ---- text helpers (free fonts, positioned by baseline) ----
#define NOFREE ((const GFXfont*)nullptr)
void gtext(const GFXfont* f, const String& t, int x, int base, bool right, uint16_t col) {
  tft.setFreeFont(f); tft.setTextColor(col); tft.setTextDatum(right ? R_BASELINE : L_BASELINE);
  tft.drawString(t, x, base, 1); tft.setFreeFont(NOFREE);
}
int gw(const GFXfont* f, const String& t) { tft.setFreeFont(f); int w = tft.textWidth(t, 1); tft.setFreeFont(NOFREE); return w; }

// ---- thick seven-segment digits (clock, ranges, times) ----
static const uint8_t SEG7[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};   // bits: a b c d e f g
void segDigit(int x, int y, int w, int h, int t, int d, uint16_t fg, uint16_t bg) {
  tft.fillRect(x, y, w, h, bg);
  if (d < 0 || d > 9) return;
  uint8_t m = SEG7[d]; int hh = (h - t) / 2;
  if (m & 1)  tft.fillRect(x + 1, y, w - 2, t, fg);
  if (m & 2)  tft.fillRect(x + w - t, y + 1, t, hh + t - 1, fg);
  if (m & 4)  tft.fillRect(x + w - t, y + hh + 1, t, h - hh - 2, fg);
  if (m & 8)  tft.fillRect(x + 1, y + h - t, w - 2, t, fg);
  if (m & 16) tft.fillRect(x, y + hh + 1, t, h - hh - 2, fg);
  if (m & 32) tft.fillRect(x, y + 1, t, hh + t - 1, fg);
  if (m & 64) tft.fillRect(x + 1, y + hh, w - 2, t, fg);
}
void segColon(int x, int y, int w, int h, int t, uint16_t fg, uint16_t bg) {
  tft.fillRect(x, y, w, h, bg);
  tft.fillRect(x + (w - t) / 2, y + h / 3 - t / 2, t, t, fg);
  tft.fillRect(x + (w - t) / 2, y + 2 * h / 3 - t / 2, t, t, fg);
}
struct SegDim { int w, t, g, cw, dw; };
bool segTight = false;                                                            // narrower digits (countdown with seconds)
SegDim sdim(int h) { SegDim d; d.w = h * 2 / 5; d.t = h / 6 < 2 ? 2 : h / 6; d.g = 2; d.cw = d.t + 2; d.dw = d.w - 1; if (segTight) { d.w = h / 3; d.g = 1; d.dw = d.w - 1; } return d; }
int segStrW(const String& t, int h) { SegDim d = sdim(h); int w = 0; for (unsigned i = 0; i < t.length(); i++) { char c = t[i]; w += (c == ':' ? d.cw : c == '-' ? d.dw : d.w) + d.g; } return w - d.g; }
void drawSegStr(const String& t, int x, int y, int h, uint16_t fg, uint16_t bg) {
  SegDim d = sdim(h);
  for (unsigned i = 0; i < t.length(); i++) {
    char c = t[i];
    if (c == ':') { segColon(x, y, d.cw, h, d.t, fg, bg); x += d.cw + d.g; }
    else if (c == '-') { tft.fillRect(x, y, d.dw, h, bg); tft.fillRect(x, y + (h - d.t) / 2, d.dw, d.t, fg); x += d.dw + d.g; }
    else { segDigit(x, y, d.w, h, d.t, c - '0', fg, bg); x += d.w + d.g; }
  }
}

// ---- clock: HH:MM big, :SS exactly half size, flush left with the logo and flush right with the date ----
const int CLK_Y = 52, CLK_H = 58, CLK_W = 38, CLK_T = 12, SEC_H = 58, SEC_W = 18, SEC_T = 6;
int pdig[6] = {-1, -1, -1, -1, -1, -1};
void drawClock(struct tm* t, bool force) {
  if (force) { tft.fillRect(0, CLK_Y, 240, CLK_H + 2, C_BG); for (int i = 0; i < 6; i++) pdig[i] = -1;
    segColon(86, CLK_Y, 14, CLK_H, 10, C_CLK, C_BG);
    segColon(187, CLK_Y + CLK_H - SEC_H, 7, SEC_H, SEC_T, C_RED, C_BG); }
  int v[6] = {t->tm_hour / 10, t->tm_hour % 10, t->tm_min / 10, t->tm_min % 10, t->tm_sec / 10, t->tm_sec % 10};
  static const int X[6] = {4, 44, 104, 144, 196, 216};
  for (int i = 0; i < 6; i++) if (pdig[i] != v[i]) {
    if (i < 4) segDigit(X[i], CLK_Y, CLK_W, CLK_H, CLK_T, v[i], C_CLK, C_BG);
    else segDigit(X[i], CLK_Y + CLK_H - SEC_H, SEC_W, SEC_H, SEC_T, v[i], C_RED, C_BG);
    pdig[i] = v[i];
  }
}

// ---- flags, drawn from a tiny spec: pattern, 4 colours, then (emblem,colour) pairs ----
uint16_t fcol(char c) { switch (c) { case 'R': return 0xF800; case 'W': return 0xFFFF; case 'G': return 0x0460; case 'B': return 0x0013; case 'L': return 0x5DFF;
  case 'Y': return 0xFFE0; case 'O': return 0xFD20; case 'M': return 0x8000; } return 0; }
void jack(int x, int y, int w, int h) {
  tft.fillRect(x, y, w, h, 0x0013);
  tft.drawLine(x, y, x + w - 1, y + h - 1, 0xFFFF); tft.drawLine(x, y + h - 1, x + w - 1, y, 0xFFFF);
  tft.drawLine(x, y + 1, x + w - 1, y + h, 0xFFFF); tft.drawLine(x, y + h - 2, x + w - 1, y - 1, 0xFFFF);
  tft.fillRect(x + w / 2 - w / 8, y, w / 4, h, 0xFFFF); tft.fillRect(x, y + h / 2 - h / 8, w, h / 4, 0xFFFF);
  tft.fillRect(x + w / 2 - 1, y, 2, h, 0xF800); tft.fillRect(x, y + h / 2 - 1, w, 2, 0xF800);
}
void crescent(int cx, int cy, int r, uint16_t col, uint16_t un) { tft.fillCircle(cx, cy, r, col); tft.fillCircle(cx + r / 2, cy, r - 1 - r / 6, un); }
void drawFlag(const char* sp) {
  const int X = 4, Y = 1, W = 50, H = 34; uint16_t c[4]; for (int i = 0; i < 4; i++) c[i] = fcol(sp[1 + i]);
  char p = sp[0]; uint16_t un = c[0];
  if (p == 'S') tft.fillRect(X, Y, W, H, c[0]);
  else if (p == 'h') { tft.fillRect(X, Y, W, H / 2, c[0]); tft.fillRect(X, Y + H / 2, W, H - H / 2, c[1]); }
  else if (p == 'H') { for (int i = 0; i < 3; i++) tft.fillRect(X, Y + i * H / 3, W, (i + 1) * H / 3 - i * H / 3, c[i]); un = c[1]; }
  else if (p == 'V') { for (int i = 0; i < 3; i++) tft.fillRect(X + i * W / 3, Y, (i + 1) * W / 3 - i * W / 3, H, c[i]); un = c[1]; }
  else if (p == 'Z') { tft.fillRect(X, Y, W, H, c[1]); tft.fillRect(X, Y, W, H / 4, c[0]); tft.fillRect(X, Y + H - H / 4, W, H / 4, c[2]); un = c[1]; }
  else if (p == 'Q') { tft.fillRect(X, Y, W, H, c[2]); tft.fillRect(X, Y, W, H / 6, c[0]); tft.fillRect(X, Y + H - H / 6, W, H / 6, c[0]);
                       tft.fillRect(X, Y + H / 6, W, H / 6, c[1]); tft.fillRect(X, Y + H - H / 3, W, H / 6, c[1]); un = c[2]; }
  else if (p == 'E') { tft.fillRect(X, Y, W / 4, H, c[0]); for (int i = 0; i < 3; i++) tft.fillRect(X + W / 4, Y + i * H / 3, W - W / 4, (i + 1) * H / 3 - i * H / 3, c[i + 1]); un = c[2]; }
  else if (p == 'B') { for (int i = 0; i < 7; i++) tft.fillRect(X, Y + i * H / 7, W, (i + 1) * H / 7 - i * H / 7, c[i & 1]); tft.fillRect(X, Y, 24, 18, c[2]); }
  int cx = X + W / 2, cy = Y + H / 2;
  for (int k = 5; sp[k] && sp[k + 1]; k += 2) {
    char e = sp[k]; uint16_t col = fcol(sp[k + 1]);
    if (e == 'c') crescent(cx - 2, cy, 9, col, un);
    else if (e == 'o') { tft.fillCircle(cx, cy, 8, col); un = col; }
    else if (e == 'd') tft.fillCircle(cx, cy, 4, col);
    else if (e == 'l') crescent(X + 11, Y + 9, 7, col, p == 'B' ? c[2] : c[0]);
    else if (e == 'w') tft.fillRect(X, Y, W / 3, H, col);
    else if (e == 't') tft.fillTriangle(X, Y, X, Y + H - 1, X + 22, Y + H / 2, col);
    else if (e == 'b') tft.fillRect(X + 8, cy - 2, W - 16, 4, col);
    else if (e == 'r') tft.fillRect(X + 11, Y + 8, 28, 18, col);
    else if (e == 'j') jack(X, Y, 25, 17);
    else if (e == 'J') jack(X, Y, W, H);
  }
  tft.drawRect(X - 1, Y - 1, W + 2, H + 2, C_DIM);
}
void drawName(const String& nm, int x, int yTop, int hgt, int maxW, uint16_t fg);
void drawHeader(struct tm* t) {
  static const char* WDF[7] = {"SUNDAY","MONDAY","TUESDAY","WEDNESDAY","THURSDAY","FRIDAY","SATURDAY"};
  static const char* WDS[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
  static const char* MO[12] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
  int hy, hm, hd; hijri(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, hy, hm, hd);
  int mi = constrain(hm - 1, 0, 11);
  tft.fillRect(0, 0, 240, CLK_Y, C_BG);
  tft.setSwapBytes(true);
  drawFlag(ct.flag);                                                              // flag at the very top, country name spelled below it (max 50 px wide = old logo width)
  { String cn = ct.name; cn.toUpperCase(); if (cn == "UNITED ARAB EMIRATES") cn = "UAE"; else if (cn == "UNITED KINGDOM") cn = "UK"; else if (cn == "UNITED STATES") cn = "USA";
    int nl = cn.length();                                                       // up to 9 letters: small 6x8 font, one letter at a time, so it stays readable in 50 px
    if (nl <= 9) { tft.setFreeFont(NOFREE); tft.setTextColor(C_TXT); tft.setTextDatum(TL_DATUM); int pitch = nl > 1 ? 45 / (nl - 1) : 6; if (pitch > 6) pitch = 6;
      int x0 = 4 + (50 - ((nl - 1) * pitch + 5)) / 2; for (int i = 0; i < nl; i++) tft.drawString(String(cn[i]), x0 + i * pitch, 39, 1); }
    else drawName(cn, 4, 38, 11, 50, C_TXT); }
  drawName(ct.abbr, 56, 1, 18, 64, C_CYAN);                    // country flag + governing body (MUIS for Singapore), same spot as before
  tft.fillRect(122, 1, 2, 17, C_TXT);                                           // separator | between MUIS and the Hijri date
  // right of the separator: Hijri date (month shortened with a dot only if it would hit the separator)
  String mon = HM[mi]; String h = String(hd) + " " + mon + " " + hy;
  while (gw(&FreeSansBold9pt7b, h) > 109 && mon.length() > 4) { mon.remove(mon.length() - 1); h = String(hd) + " " + mon + ". " + hy; }
  gtext(&FreeSansBold9pt7b, h, 234, 14, true, C_TXT);
  // under the M of MUIS: WEEKDAY + date, yellow, as tall as the free space allows (full weekday if it still reads, else 3 letters)
  String tail = String(" ") + t->tm_mday + " " + MO[t->tm_mon] + " " + (t->tm_year + 1900);
  String g = String(WDF[t->tm_wday]) + tail;
  tft.setFreeFont(&FreeSansBold18pt7b); int nat = tft.textWidth(g, 1); tft.setFreeFont(NOFREE);
  if (nat > 375) g = String(WDS[t->tm_wday]) + tail;                              // would be squeezed below ~48%
  drawName(g, 56, 21, 26, 178, C_YEL);
  tft.drawFastHLine(4, 50, 232, C_DIM);
}

// ---- prayer data ----
int findDay(int key) { for (int i = 0; i < 8; i++) if (st.days[i].key == key) return i; return -1; }

const int16_t* timesFor(time_t now, int off) {          // exact day if cached, otherwise nearest cached day (times drift < 1 min/day)
  int key = dayKeyOff(now, off);
  int i = findDay(key); if (i >= 0) return st.days[i].p;
  long best = 1L << 30; int bi = -1;
  for (int k = 0; k < 8; k++) if (st.days[k].key > 0) { long d = labs(dayNum(st.days[k].key) - dayNum(key)); if (d < best) { best = d; bi = k; } }
  return bi >= 0 ? st.days[bi].p : nullptr;
}

int parseHM(const char* s, bool pm) {
  int h = 0, m = 0; if (!s || sscanf(s, "%d%*[: ]%d", &h, &m) != 2) return -1;
  if (pm && h < 12) h += 12;                       // older MUIS tables use 12h for Zohor..Isyak
  return h * 60 + m;
}
bool fetchMuisDay(int key) {
  char date[12]; snprintf(date, sizeof date, "%04d-%02d-%02d", key / 10000, (key / 100) % 100, key % 100);
  String url = String(MUIS_URL) + "%7B%22Date%22%3A%22" + date + "%22%7D";
  BearSSL::WiFiClientSecure c; c.setInsecure(); c.setBufferSizes(1024, 512); c.setTimeout(8000);
  HTTPClient http; http.useHTTP10(true); http.setTimeout(8000);
  bool ok = false;
  if (http.begin(c, url) && http.GET() == 200) {
    JsonDocument filter; filter["result"]["records"][0] = true;
    JsonDocument d;
    if (!deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter))) {
      JsonObject r = d["result"]["records"][0];
      if (!r.isNull()) {
        int v[6]; bool good = true;
        for (int i = 0; i < 6; i++) { v[i] = parseHM(r[NAMES[i]] | "", i >= 2); if (v[i] < 0) good = false; }
        if (good) {
          int slot = findDay(key);
          if (slot < 0) { slot = 0; for (int i = 0; i < 8; i++) { if (st.days[i].key == 0) { slot = i; break; } if (st.days[i].key < st.days[slot].key) slot = i; } }
          st.days[slot].key = key; for (int i = 0; i < 6; i++) st.days[slot].p[i] = v[i];
          saveStore(); ok = true;
        }
      }
    }
  }
  http.end();
  return ok;
}
String urlEnc(const char* s) { String o; for (; *s; s++) { if (isalnum((unsigned char)*s)) o += *s; else { char b[4]; snprintf(b, sizeof b, "%%%02X", (unsigned char)*s); o += b; } } return o; }
bool storeDay(int key, const int* v) {
  int slot = findDay(key);
  if (slot < 0) { slot = 0; for (int i = 0; i < 8; i++) { if (st.days[i].key == 0) { slot = i; break; } if (st.days[i].key < st.days[slot].key) slot = i; } }
  st.days[slot].key = key; for (int i = 0; i < 6; i++) st.days[slot].p[i] = v[i];
  saveStore(); return true;
}
bool fetchAladhanDay(int key) {                      // any country: api.aladhan.com with that country's official method
  char date[12]; snprintf(date, sizeof date, "%02d-%02d-%04d", key % 100, (key / 100) % 100, key / 10000);
  String url = String("https://api.aladhan.com/v1/timingsByCity/") + date + "?city=" + urlEnc(ct.city) + "&country=" + urlEnc(ct.name) + "&method=" + ct.method + "&school=" + ct.school;
  BearSSL::WiFiClientSecure c; c.setInsecure(); c.setBufferSizes(1024, 512); c.setTimeout(8000);
  HTTPClient http; http.useHTTP10(true); http.setTimeout(8000);
  bool ok = false;
  if (http.begin(c, url) && http.GET() == 200) {
    JsonDocument filter; filter["data"]["timings"] = true;
    JsonDocument d;
    if (!deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter))) {
      JsonObject r = d["data"]["timings"]; static const char* K[6] = {"Fajr", "Sunrise", "Dhuhr", "Asr", "Maghrib", "Isha"};
      int v[6]; bool good = !r.isNull();
      for (int i = 0; good && i < 6; i++) { v[i] = parseHM(r[K[i]] | "", false); if (v[i] < 0) good = false; }
      if (good) ok = storeDay(key, v);
    }
  }
  http.end();
  return ok;
}
bool fetchDay(int key) { return cfg.ctry == 0 ? fetchMuisDay(key) : fetchAladhanDay(key); }
void ensureDays(time_t now, uint32_t ms) {            // keep yesterday..+6 days cached; one HTTPS request at a time
  if (!WiFi.isConnected()) return;
  if (lastMuisTry && ms - lastMuisTry < (muisFail ? 1800000UL : 15000UL)) return;
  static const int order[8] = {0, 1, -1, 2, 3, 4, 5, 6};
  for (int k = 0; k < 8; k++) {
    int key = dayKeyOff(now, order[k]);
    if (findDay(key) < 0) { lastMuisTry = ms ? ms : 1; muisFail = !fetchDay(key); return; }
  }
}

// ---- next prayer / ranges (Shafi'i) ----
struct Ev { long abs; int idx; };          // abs = minutes since today's 00:00 (negative = yesterday)
String hhmm(long m) { m = ((m % 1440) + 1440) % 1440; char b[8]; snprintf(b, sizeof b, "%02ld:%02ld", m / 60, m % 60); return String(b); }
String rng(long a, long b) { return hhmm(a) + "-" + hhmm(b - 1); }

struct Info {
  bool ok; int nextIdx; long nextAbs; long secsLeft;
  String curLine; String curName; int nEx; String ex[20];
};
Info computeInfo(time_t now, struct tm* t) {
  Info I; I.ok = false; I.nEx = 0; I.nextIdx = 0; I.nextAbs = 0; I.secsLeft = 0;
  Ev ev[24]; int n = 0;
  for (int off = -1; off <= 2; off++) { const int16_t* p = timesFor(now, off); if (!p) return I; for (int i = 0; i < 6; i++) ev[n++] = {off * 1440L + p[i], i}; }
  long nowSec = (long)t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
  int c = -1; for (int i = 0; i < n; i++) if (ev[i].abs * 60 <= nowSec) c = i;
  if (c < 0 || c + 1 >= n) return I;
  int nx = -1; for (int i = c + 1; i < n; i++) if (ev[i].idx != 1) { nx = i; break; }
  if (nx < 0) return I;
  I.ok = true; I.nextIdx = ev[nx].idx; I.nextAbs = ev[nx].abs; I.secsLeft = ev[nx].abs * 60 - nowSec;
  int ci = ev[c].idx; long cs = ev[c].abs, ce = ev[c + 1].abs;
  if (ci == 1) {                                                // after sunrise: Syuruk (no prayer) then Dhuha
    long dh = cs + DHUHA_AFTER_SYURUK;
    if (nowSec < dh * 60) { I.curName = "Syuruk"; I.curLine = "Syuruk " + rng(cs, dh); }
    else { I.curName = "Dhuha"; I.curLine = "Dhuha " + rng(dh, ce - DHUHA_BEFORE_ZOHOR + 1); }
  } else { I.curName = NAMES[ci]; I.curLine = String(NAMES[ci]) + " " + rng(cs, ce); }

  // every period of the day, in time order, for the rolling green box. "Name|range". Sunnah windows = the whole time of the related prayer
  const int16_t* p0 = timesFor(now, 0); const int16_t* p1 = timesFor(now, 1);
  if (p0 && p1) {
    long sub2 = 1440L + p1[0], dh = p0[1] + DHUHA_AFTER_SYURUK, dhe = p0[2] - DHUHA_BEFORE_ZOHOR, mg = p0[4];
    char P = profile(); bool fri = t->tm_wday == 5, sh = (P == 'S' || P == 'H');   // S = Shafi'i/Hanbali (10 rakaat), H = Hanafi (12), M = Maliki (only the Fajr sunnah is shown), J = Jafari (nafilah)
    auto add = [&](const char* nm, String r) { if (I.nEx < 20) I.ex[I.nEx++] = String(nm) + "|" + r; };
    add(P == 'J' ? "Nafilah Subuh" : "Qabliyah Subuh", rng(p0[0], p0[1]));
    add("Subuh", rng(p0[0], p0[1]));
    add("Syuruk", rng(p0[1], dh));
    add("Dhuha", rng(dh, dhe + 1));
    if (P == 'J') add("Nafilah Zohor", rng(p0[2], p0[3])); else if (sh) add("Qabliyah Zohor", rng(p0[2], p0[3]));
    add("Zohor", rng(p0[2], p0[3]));
    if (fri) {
      if (cfg.ctry == 0) { add("Jumaat Sesi 1", hhmm(p0[2])); add("Jumaat Sesi 2", "14:00"); }          // MUIS: session 1 = Zohor, session 2 from 2:00 PM
      else add((cfg.ctry >= 1 && cfg.ctry <= 3) ? "Jumaat" : "Jumuah", hhmm(p0[2] + jumOff()));        // Zohor + configurable minutes
    }
    if (sh) add("Ba'diyah Zohor", rng(p0[2], p0[3]));
    if (P == 'J') add("Nafilah Asar", rng(p0[3], p0[4]));
    add("Asar", rng(p0[3], p0[4]));
    add("Maghrib", rng(p0[4], p0[5]));
    if (P == 'J') add("Nafilah Maghrib", rng(p0[4], p0[5])); else if (sh) add("Ba'diyah Maghrib", rng(p0[4], p0[5]));
    add("Isyak", rng(p0[5], sub2));
    if (P == 'J') add("Nafilah Isyak", rng(p0[5], sub2)); else if (sh) add("Ba'diyah Isyak", rng(p0[5], sub2));
    add("Witr", rng(p0[5], sub2));
    add("Tahajjud", rng(mg + (sub2 - mg) * 2 / 3, sub2));
  }
  return I;
}

// ---- icons (drawn with primitives) ----
void iconMoon(int cx, int cy, uint16_t col, uint16_t bg) {
  tft.fillCircle(cx, cy, 8, col); tft.fillCircle(cx + 4, cy - 2, 7, bg);                    // crescent
  tft.fillRect(cx + 5, cy - 2, 3, 3, col); tft.fillRect(cx + 9, cy + 4, 2, 2, col);        // stars
  tft.fillRect(cx + 3, cy - 8, 2, 2, col);
}
void iconSun(int cx, int cy, uint16_t col, uint16_t bg) {
  tft.fillCircle(cx, cy, 8, col); tft.fillRect(cx - 10, cy + 1, 21, 10, bg);               // half sun
  tft.fillRect(cx - 12, cy + 2, 25, 2, col); tft.fillRect(cx - 8, cy + 6, 17, 2, col);     // horizon
  tft.fillRect(cx - 1, cy - 14, 3, 4, col); tft.drawLine(cx - 12, cy - 8, cx - 9, cy - 5, col); tft.drawLine(cx + 12, cy - 8, cx + 9, cy - 5, col);
}
void panel(int y, int h, uint16_t fill, uint16_t border) {
  tft.fillRoundRect(4, y, 232, h, 8, fill); tft.drawRoundRect(4, y, 232, h, 8, border); tft.drawRoundRect(5, y + 1, 230, h - 2, 7, border);
}

// layout (y): header 0-50 | clock 52-110 | CURRENT 112-151 | NEXT 154-193 | WIFI 196-235
const int A_Y = 112, B_Y = 152, C_Y = 192;
String boxAKey = "\x01";
// Prayer name drawn at ONE fixed height for every prayer (cap height hgt); only the width is squeezed when it would not fit.
// Rendered at 18pt bold into a 1-bit sprite, then resampled (OR-coverage keeps strokes solid).
TFT_eSprite nsp = TFT_eSprite(&tft);
bool nameStretch = false;   // true: stretch the text to exactly maxW wide
void drawName(const String& nm, int x, int yTop, int hgt, int maxW, uint16_t fg) {
  tft.setFreeFont(&FreeSansBold18pt7b); int sw = tft.textWidth(nm, 1); tft.setFreeFont(NOFREE);
  const int SH = 30, CAP = 26, BASE = 28;                      // sprite height, glyph cap height, baseline row
  nsp.setColorDepth(1);
  if (!nsp.createSprite(sw + 2, SH)) return;
  nsp.fillSprite(0); nsp.setFreeFont(&FreeSansBold18pt7b); nsp.setTextColor(1); nsp.setTextDatum(L_BASELINE); nsp.drawString(nm, 0, BASE, 1);
  int top = BASE - CAP + 1;
  int nw = sw * hgt / CAP; int dw = (nw < maxW && !nameStretch) ? nw : maxW; if (dw < 8) dw = 8;
  for (int dy = 0; dy < hgt; dy++) {
    int sy0 = top + dy * CAP / hgt, sy1 = top + ((dy + 1) * CAP + hgt - 1) / hgt; if (sy1 <= sy0) sy1 = sy0 + 1; if (sy1 > BASE + 1) sy1 = BASE + 1;
    int runStart = -1;
    for (int dx = 0; dx <= dw; dx++) {
      bool on = false;
      if (dx < dw) {
        int sx0 = dx * sw / dw, sx1 = ((dx + 1) * sw + dw - 1) / dw; if (sx1 <= sx0) sx1 = sx0 + 1;
        for (int yy = sy0; yy < sy1 && !on; yy++) for (int xx = sx0; xx < sx1; xx++) if (nsp.readPixel(xx, yy)) { on = true; break; }
      }
      if (on && runStart < 0) runStart = dx;
      if (!on && runStart >= 0) { tft.drawFastHLine(x + runStart, yTop + dy, dx - runStart, fg); runStart = -1; }
    }
  }
  nsp.deleteSprite();
}
void drawNameC(const String& nm, int cx, int yTop, int hgt, uint16_t fg) {
  tft.setFreeFont(&FreeSansBold18pt7b); int sw = tft.textWidth(nm, 1); tft.setFreeFont(NOFREE);
  int w = sw * hgt / 26; if (w > 236) w = 236;
  drawName(nm, cx - w / 2, yTop, hgt, 236, fg);
}
// name (fixed height) on the left, seven-segment range (fixed height) on the right
const int NAME_H = 24, RANGE_H = 22;
void drawNameRange(int y0, int boxH, int tx, const String& nm, const String& rg, uint16_t fg, uint16_t bg) {
  int rx = 228 - segStrW(rg, RANGE_H);
  drawSegStr(rg, rx, y0 + (boxH - RANGE_H) / 2, RANGE_H, fg, bg);
  int avail = rx - tx - 8, sp = nm.indexOf(' ');
  if (sp > 0) {                                                                         // two-word name: one word above the other, both stretched to the full width before the time
    nameStretch = true; drawName(nm.substring(0, sp), tx, y0 + 2, 16, avail, fg); drawName(nm.substring(sp + 1), tx, y0 + 20, 16, avail, fg); nameStretch = false;
  } else drawName(nm, tx, y0 + (boxH - NAME_H) / 2, NAME_H, avail, fg);
}
void drawBoxA(const String& label, const String& name, const String& rg) {
  panel(A_Y, 38, C_BRN, C_BRNB);
  iconMoon(17, A_Y + 19, C_GOLD, C_BRN);
  drawNameRange(A_Y, 38, 32, name, rg, C_GOLD, C_BRN);                               // no label: name + range fill the box
}
void paren(int x, int y, int h, bool left, uint16_t c) {                           // soft bracket, 6 px wide, 2 px thick
  static const int xs[5] = {4, 1, 0, 1, 4}; int ys[5] = {0, h / 4, h / 2, 3 * h / 4, h - 1};
  for (int k = 0; k < 4; k++) for (int d = 0; d < 2; d++) {
    int xa = left ? x + xs[k] + d : x + 5 - xs[k] - d, xb = left ? x + xs[k + 1] + d : x + 5 - xs[k + 1] - d;
    tft.drawLine(xa, y + ys[k], xb, y + ys[k + 1], c);
  }
}
int cdX() { segTight = true; int w = segStrW("00:00:00", RANGE_H); segTight = false; return 228 - (w + 2 * 8); }                // left edge of the "( hh:mm )" countdown
void drawBoxB(bool isNext, const String& nm, const String& value, const String& label) {
  panel(B_Y, 38, C_GF, C_GFB);                                                          // no icon, no labels in the green box
  if (!isNext) { drawNameRange(B_Y, 38, 12, nm, value, C_TXT, C_GF); return; }
  int vx = cdX() - 10 - segStrW(value, RANGE_H);                                         // prayer time, then the countdown at the right
  drawSegStr(value, vx, B_Y + (38 - RANGE_H) / 2, RANGE_H, C_TXT, C_GF);
  drawName(nm, 12, B_Y + (38 - NAME_H) / 2, NAME_H, vx - 12 - 8, C_TXT);
}
int buildSeq(const Info& I, String* seq) {                          // periods that follow the next prayer, in time order, wrapping round
  String nx = NAMES[I.nextIdx]; int ns = 0, p = -1;
  for (int i = 0; i < I.nEx; i++) if (I.ex[i].substring(0, I.ex[i].indexOf('|')) == nx) p = i;
  if (p >= 0) { for (int k = 1; k < I.nEx; k++) seq[ns++] = I.ex[(p + k) % I.nEx]; }
  else for (int i = 0; i < I.nEx; i++) seq[ns++] = I.ex[i];
  return ns;
}
String cdKey;
void drawNext(time_t now, struct tm* t, bool force) {
  if (force) { tft.fillRect(0, A_Y - 2, 240, 94, C_BG); boxAKey = rowAKey = rowCKey = "\x01"; }
  Info I = computeInfo(now, t);
  if (!I.ok) {
    if (rowAKey != "none") { String m = WiFi.isConnected() ? "Loading prayer times" : "Waiting for WiFi"; tft.fillRect(0, A_Y - 2, 240, 94, C_BG); gtext(&FreeSansBold9pt7b, m, 120 + gw(&FreeSansBold9pt7b, m) / 2, 160, true, C_CYAN); rowAKey = "none"; boxAKey = "\x01"; }
    return;
  }
  // CURRENT box: always the current prayer (no rotation)
  if (I.curLine != boxAKey) {
    int sp = I.curLine.indexOf(' '); String nm = I.curLine.substring(0, sp), rg = I.curLine.substring(sp + 1); nm.toUpperCase();
    drawBoxA("CURRENT PRAYER:", nm, rg);
    boxAKey = I.curLine;
  }
  // GREEN box: one full cycle, 5 s each: NEXT prayer (with countdown), then every following period in time order, wrapping round; never back-and-forth
  String nxName = NAMES[I.nextIdx]; String seq[20]; int ns = buildSeq(I, seq);
  int pos = (int)((millis() / 5000) % (ns + 1));
  bool showNext = (pos == 0);
  String keyB = showNext ? "N" + String(I.nextIdx) + "_" + I.nextAbs : "O" + seq[pos - 1];
  if (keyB != rowAKey) {
    if (showNext) { String nm = nxName; nm.toUpperCase(); drawBoxB(true, nm, hhmm(I.nextAbs), "NEXT PRAYER:"); }
    else { String o = seq[pos - 1]; int sp = o.indexOf('|'); String nm = o.substring(0, sp); nm.toUpperCase(); drawBoxB(false, nm, o.substring(sp + 1), "OTHER PRAYERS:"); }
    rowAKey = keyB; cdKey = "";                                                         // box was repainted: countdown must be drawn again
  }
  if (showNext) {                                                                     // countdown "(hh:mm:ss)", same height as the prayer time
    long sl = I.secsLeft; if (sl < 0) sl = 0;
    char cd[12]; snprintf(cd, sizeof cd, "%02ld:%02ld:%02ld", sl / 3600, (sl / 60) % 60, sl % 60);
    bool red = sl <= 120; String key = keyB + (red ? "r" : "n");
    uint16_t col = red ? C_REDB : C_TXT; int x = cdX(), y = B_Y + (38 - RANGE_H) / 2;
    segTight = true; int cw = segStrW(cd, RANGE_H);
    if (key != cdKey) {                                                                // first draw / box repainted / colour change: brackets too
      cdKey = key; tft.fillRect(x - 2, B_Y + 4, 232 - (x - 2) - 2, 30, C_GF);
      paren(x, y, RANGE_H, true, col); paren(x + 8 + cw + 2, y, RANGE_H, false, col);
    }
    drawSegStr(cd, x + 8, y, RANGE_H, col, C_GF);                                      // digits repaint themselves every second
    segTight = false;
  }
}

// 4-element wifi icon: dot + 3 arcs, lit according to signal level 0..4
void drawWifi(int x, int y, int lvl, uint16_t on = C_TXT, uint16_t off = 0x5DDF) {
  int cx = x + 12, cy = y + 16;
  tft.fillCircle(cx, cy, 2, lvl >= 1 ? on : off);
  static const int R[3] = {7, 12, 17};
  for (int k = 0; k < 3; k++) {
    uint16_t col = (lvl >= k + 2) ? on : off;
    for (int a = -48; a <= 48; a += 3) {
      float rad = a * 0.0174533f;
      for (int r = R[k]; r <= R[k] + 1; r++) tft.drawPixel(cx + (int)roundf(r * sinf(rad)), cy - (int)roundf(r * cosf(rad)), col);
    }
  }
}
int wifiLevel() { if (!WiFi.isConnected()) return 0; int r = WiFi.RSSI(); return r > -55 ? 4 : r > -67 ? 3 : r > -78 ? 2 : 1; }
String castLine = "Warna 94.2FM playing on Xiaomi Smart Speaker in Living Room";
String radioText() { return st.castActive ? castLine : radioLine; }
bool showRadioPhase() { return radioText().length() > 0 && ((millis() / 5000) & 1); }
String stripKey() { return String(showRadioPhase()) + "|" + WiFi.SSID() + "|" + wifiLevel() + "|" + WiFi.localIP().toString() + "|" + radioText(); }

// solid Wi-Fi "fan": filled from the bottom up in proportion to signal level 0..4; the unfilled top stays empty (dark)
void drawWifiFan(int cx, int cy, int R, int lvl, uint16_t on, uint16_t off) {
  int fillTo = (R * lvl + 3) / 4;
  for (int dy = 0; dy <= R; dy++) {
    int hw = (int)(dy * 0.839f), hc = (int)sqrtf((float)(R * R - dy * dy)); if (hc < hw) hw = hc;
    tft.drawFastHLine(cx - hw, cy - dy, 2 * hw + 1, dy <= fillTo ? on : off);
  }
}
void drawStrip() {
  tft.fillRect(0, C_Y - 2, 240, 44, C_BG);
  if (showRadioPhase()) {
    tft.fillRoundRect(4, C_Y, 232, 40, 8, C_CYAN);
    tft.setTextFont(2); tft.setTextColor(C_BG); tft.setTextWrap(true);
    tft.setCursor(10, C_Y + 3); tft.print(radioText());
    tft.setCursor(11, C_Y + 3); tft.print(radioText());
  } else {
    panel(C_Y, 40, C_BF, C_BFB);
    bool on = WiFi.isConnected();
    String ssid = on ? WiFi.SSID() : String("connecting...");
    String band = on ? ((WiFi.channel() >= 1 && WiFi.channel() <= 14) ? "2.4GHz" : "5GHz") : String("");
    while (ssid.length() > 3 && gw(&FreeSansBold9pt7b, ssid) + 8 + gw(&FreeSansBold9pt7b, band) > 192) ssid.remove(ssid.length() - 1);
    gtext(&FreeSansBold9pt7b, ssid, 10, C_Y + 14, false, C_TXT);
    if (on) gtext(&FreeSansBold9pt7b, band, 10 + gw(&FreeSansBold9pt7b, ssid) + 8, C_Y + 14, false, C_CYAN);
    String ip = on ? WiFi.localIP().toString() + ":80" : String("no network");
    drawName(ip, 8, C_Y + 19, 17, 198, C_TXT);                                       // big IP:PORT
    tft.fillRoundRect(208, C_Y + 4, 26, 32, 5, C_BG);                                    // black tile at the right end
    drawWifiFan(221, C_Y + 31, 19, wifiLevel(), C_YEL, 0x2100);                         // solid yellow wifi, fill = strength
  }
  lastStrip = stripKey();
}

void drawSetupScreen() {                                         // big, readable lines (drawName = fat 18pt font scaled to the line height)
  tft.fillScreen(C_BG);
  drawNameC("WiFi setup", 120, 3, 26, C_YEL);
  drawNameC("Can't find your WiFi", 120, 34, 22, C_TXT);
  drawNameC("1. Join this WiFi:", 120, 66, 22, C_CYAN);
  tft.fillRoundRect(8, 92, 224, 38, 7, C_GRN);
  drawNameC("SmallTV-Setup", 120, 97, 28, C_TXT);
  drawNameC("2. Then open:", 120, 138, 22, C_CYAN);
  tft.fillRoundRect(8, 164, 224, 38, 7, C_GRN);
  drawNameC("192.168.4.1", 120, 169, 28, C_TXT);
  drawNameC("(opens by itself)", 120, 210, 20, C_LIME);
}

// ---- Wi-Fi ----
void addNetworks() {
  if (strlen(WIFI_SSID_1)) wifiMulti.addAP(WIFI_SSID_1, WIFI_PASS_1);   // built-in networks from secrets.h (2.4 GHz); all optional
  if (strlen(WIFI_SSID_2)) wifiMulti.addAP(WIFI_SSID_2, WIFI_PASS_2);
  if (strlen(WIFI_SSID_3)) wifiMulti.addAP(WIFI_SSID_3, WIFI_PASS_3);
  if (strlen(WIFI_SSID_4)) wifiMulti.addAP(WIFI_SSID_4, WIFI_PASS_4);
  if (st.ssid[0]) wifiMulti.addAP(st.ssid, st.pass);      // network entered via the phone setup page
}


void startSetup() {
  apOn = true;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("SmallTV-Setup");
  dns.start(53, "*", WiFi.softAPIP());                     // captive portal: any name -> setup page
  drawSetupScreen();
}
void stopSetup() {
  apOn = false; dns.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA);
  tft.fillScreen(C_BG); lastDay = -2; fullRedraw = true;
}
String wifiPage() {
  String o = "<html><head><meta name=viewport content='width=device-width,initial-scale=1'></head><body style='font-family:sans-serif;max-width:420px;margin:20px auto'>"
             "<h2>SmallTV WiFi setup</h2><form action='/wifi' method='get'>SSID<br><select name=s style='width:100%;font-size:18px'>";
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) o += "<option>" + WiFi.SSID(i) + "</option>";
  o += "</select><br><br>Password<br><input name=p type=password style='width:100%;font-size:18px'><br><br><input type=submit value='Save and connect' style='font-size:18px'></form></body></html>";
  return o;
}


// ---- Cast: start Warna 94.2FM on the Xiaomi (Google Cast) speaker at prayer time, stop + restore volume ~7 min later ----
#define RADIO_URL "https://playerservices.streamtheworld.com/api/livestream-redirect/WARNA942FM_PREM.aac"
#define RADIO_TITLE "Warna 94.2FM"
#define PLAY_SECONDS 420
static const float PRAYER_VOL[6] = {0.30f, 0.0f, 0.40f, 0.40f, 0.45f, 0.25f};   // Subuh, (Syuruk none), Zohor, Asar, Maghrib, Isyak
static const char* NS_CONN = "urn:x-cast:com.google.cast.tp.connection";
static const char* NS_RECV = "urn:x-cast:com.google.cast.receiver";
static const char* NS_MEDIA = "urn:x-cast:com.google.cast.media";
static const char* NS_HB = "urn:x-cast:com.google.cast.tp.heartbeat";
BearSSL::WiFiClientSecure* ccl = nullptr;
int castReq = 1;
String castLog;

void pbVar(uint8_t* b, int& n, uint32_t v) { while (v > 127) { b[n++] = (v & 0x7F) | 0x80; v >>= 7; } b[n++] = v; }
void castSend(const char* ns, const char* dst, const String& payload) {
  uint8_t h[200]; int n = 0;
  h[n++] = 0x08; h[n++] = 0x00;
  h[n++] = 0x12; h[n++] = 8; memcpy(h + n, "sender-0", 8); n += 8;
  int dl = strlen(dst); h[n++] = 0x1A; h[n++] = dl; memcpy(h + n, dst, dl); n += dl;
  int nl = strlen(ns); h[n++] = 0x22; h[n++] = nl; memcpy(h + n, ns, nl); n += nl;
  h[n++] = 0x28; h[n++] = 0x00;
  h[n++] = 0x32; pbVar(h, n, payload.length());
  uint32_t total = n + payload.length();
  uint8_t pre[4] = {(uint8_t)(total >> 24), (uint8_t)(total >> 16), (uint8_t)(total >> 8), (uint8_t)total};
  ccl->write(pre, 4); ccl->write(h, n); ccl->write((const uint8_t*)payload.c_str(), payload.length());
}
bool castRead(String& out, uint32_t timeoutMs) {
  static char buf[3600];
  uint32_t t0 = millis();
  while (ccl->available() < 4) { if (millis() - t0 > timeoutMs || (!ccl->connected() && !ccl->available())) return false; delay(5); }
  uint8_t pre[4]; ccl->read(pre, 4);
  uint32_t len = ((uint32_t)pre[0] << 24) | ((uint32_t)pre[1] << 16) | ((uint32_t)pre[2] << 8) | pre[3];
  uint32_t got = 0;
  while (got < len) {
    if (millis() - t0 > timeoutMs + 3000) return false;
    uint8_t tmp[128]; int r = ccl->read(tmp, min((uint32_t)sizeof tmp, len - got));
    if (r > 0) { for (int i = 0; i < r; i++) if (got + i < sizeof buf - 1) buf[got + i] = tmp[i] ? tmp[i] : ' '; got += r; } else delay(5);
  }
  buf[min(len, (uint32_t)sizeof buf - 1)] = 0; out = String(buf);
  if (out.indexOf("\"PING\"") >= 0) castSend(NS_HB, "receiver-0", "{\"type\":\"PONG\"}");
  return true;
}
String jv(const String& s, const String& key, int from = 0) {
  int i = s.indexOf("\"" + key + "\":", from); if (i < 0) return "";
  i += key.length() + 3; while (i < (int)s.length() && s[i] == ' ') i++;
  if (s[i] == '"') { int j = s.indexOf('"', i + 1); return j > 0 ? s.substring(i + 1, j) : ""; }
  int j = i; while (j < (int)s.length() && s[j] != ',' && s[j] != '}' && s[j] != ']') j++;
  return s.substring(i, j);
}
const char* castTarget = nullptr;                                // set while playing on a specific speaker
bool castOpen() {
  IPAddress ip; ip.fromString(castTarget ? castTarget : spkIp());
  if (ccl) { delete ccl; ccl = nullptr; }
  ccl = new BearSSL::WiFiClientSecure(); ccl->setInsecure(); ccl->setBufferSizes(4096, 1024); ccl->setTimeout(6000);
  if (!ccl->connect(ip, 8009)) { castLog = "connect failed"; delete ccl; ccl = nullptr; return false; }
  castSend(NS_CONN, "receiver-0", "{\"type\":\"CONNECT\"}");
  return true;
}
void castClose() { if (ccl) { castSend(NS_CONN, "receiver-0", "{\"type\":\"CLOSE\"}"); ccl->flush(); ccl->stop(); delete ccl; ccl = nullptr; } }
struct CastSt { bool ok = false; float vol = -1; bool muted = false; String transport, session; bool app = false; };
CastSt castStatus(uint32_t timeoutMs) {
  CastSt c; castSend(NS_RECV, "receiver-0", String("{\"type\":\"GET_STATUS\",\"requestId\":") + castReq++ + "}");
  uint32_t t0 = millis(); String f;
  while (millis() - t0 < timeoutMs) {
    if (!castRead(f, timeoutMs - (millis() - t0))) break;
    if (f.indexOf("RECEIVER_STATUS") >= 0) {
      int iv = f.indexOf("\"volume\":{");
      if (iv >= 0) { c.vol = jv(f, "level", iv).toFloat(); c.muted = jv(f, "muted", iv) == "true"; c.ok = true; }
      c.transport = jv(f, "transportId"); c.session = jv(f, "sessionId"); c.app = f.indexOf("\"applications\"") >= 0;
      if (c.ok) break;
    }
  }
  return c;
}
void castVolume(float level, bool muted) {
  String v = level >= 0 ? String("{\"level\":") + String(level, 2) + ",\"muted\":" + (muted ? "true" : "false") + "}" : String("{\"muted\":") + (muted ? "true" : "false") + "}";
  castSend(NS_RECV, "receiver-0", String("{\"type\":\"SET_VOLUME\",\"volume\":") + v + ",\"requestId\":" + castReq++ + "}");
}
bool castStartRadio(float level, int8_t* orig) {
  if (!castOpen()) return false;
  CastSt s = castStatus(5000);
  if (!s.ok) { castLog = "no status"; castClose(); return false; }
  if (orig) *orig = (int8_t)(s.vol * 100 + 0.5f);
  castVolume(level, false);
  castSend(NS_RECV, "receiver-0", String("{\"type\":\"LAUNCH\",\"appId\":\"CC1AD845\",\"requestId\":") + castReq++ + "}");
  String transport, f; uint32_t t0 = millis();
  while (millis() - t0 < 10000 && !transport.length()) {
    if (!castRead(f, 3000)) continue;
    if (f.indexOf("RECEIVER_STATUS") >= 0 && f.indexOf("CC1AD845") >= 0) transport = jv(f, "transportId");
  }
  if (!transport.length()) { castLog = "launch failed"; castClose(); return false; }
  castSend(NS_CONN, transport.c_str(), "{\"type\":\"CONNECT\"}");
  castSend(NS_MEDIA, transport.c_str(), String("{\"type\":\"LOAD\",\"requestId\":") + castReq++ + ",\"autoplay\":true,\"media\":{\"contentId\":\"" RADIO_URL "\",\"streamType\":\"LIVE\",\"contentType\":\"audio/aac\",\"metadata\":{\"metadataType\":3,\"title\":\"" RADIO_TITLE "\"}}}");
  bool playing = false; t0 = millis();
  while (millis() - t0 < 9000 && !playing) { if (castRead(f, 2000) && f.indexOf("MEDIA_STATUS") >= 0 && f.indexOf("PLAYING") >= 0) playing = true; }
  castLog = playing ? "playing" : "load sent (not confirmed)";
  castClose();
  return true;
}
bool castStop(int origVol) {
  if (!castOpen()) return false;
  castVolume(-1, true);                                     // mute first so nothing blasts while stopping
  CastSt s = castStatus(4000);
  if (s.ok && s.session.length()) castSend(NS_RECV, "receiver-0", String("{\"type\":\"STOP\",\"sessionId\":\"") + s.session + "\",\"requestId\":" + castReq++ + "}");
  uint32_t t0 = millis(); String f; while (millis() - t0 < 1500) castRead(f, 300);
  castVolume(-1, false);                                    // unmute (separate message: a combined level+mute message left it muted)
  t0 = millis(); while (millis() - t0 < 600) castRead(f, 200);
  castVolume(origVol >= 0 ? origVol / 100.0f : 0.20f, false);   // restore original volume
  t0 = millis(); while (millis() - t0 < 800) castRead(f, 200);
  castLog = "stopped, volume restored";
  castClose();
  return true;
}
// ---- azan takeover: whole screen blinks the prayer name + its time range while the radio plays ----
int azanTestIdx = -1; uint32_t azanTestUntil = 0; bool azanShown = false; int azanPhase = -1; int azanLast = -1;
int azanNow(time_t now) {
  if (azanTestUntil && (int32_t)(azanTestUntil - millis()) > 0) return azanTestIdx;
  azanTestUntil = 0;
  if (!st.castActive) return -1;
  time_t cs = st.castStart; struct tm c; localtime_r(&cs, &c); long sec = c.tm_hour * 3600L + c.tm_min * 60 + c.tm_sec;
  const int16_t* p = timesFor(cs, 0); if (!p) return -1;
  static const int idx[5] = {0, 2, 3, 4, 5};
  for (int k = 0; k < 5; k++) { long d = sec - p[idx[k]] * 60L; if (d >= -120 && d <= 1200) return idx[k]; }
  return -1;
}
void softDigit(int x, int y, int w, int h, int t, int d, uint16_t fg) {   // rounded LED-style digit with visible gaps between segments
  if (d < 0 || d > 9) return; uint8_t m = SEG7[d]; int hh = (h - t) / 2, r = t / 2, g = 2, bw = w - 2 * t - 2 * g;
  if (m & 1)  tft.fillRoundRect(x + t + g, y, bw, t, r, fg);
  if (m & 64) tft.fillRoundRect(x + t + g, y + hh, bw, t, r, fg);
  if (m & 8)  tft.fillRoundRect(x + t + g, y + h - t, bw, t, r, fg);
  if (m & 32) tft.fillRoundRect(x, y + g, t, hh + t - 2 * g, r, fg);
  if (m & 2)  tft.fillRoundRect(x + w - t, y + g, t, hh + t - 2 * g, r, fg);
  if (m & 16) tft.fillRoundRect(x, y + hh + g, t, h - hh - 2 * g, r, fg);
  if (m & 4)  tft.fillRoundRect(x + w - t, y + hh + g, t, h - hh - 2 * g, r, fg);
}
void drawAzan(time_t now, int i, bool on, bool full) {
  if (full) {                                                  // static part: dark-green border, name box, cyan times with a white "to"
    tft.fillScreen(C_BG);
    tft.drawRect(0, 0, 240, 240, C_DKGRN); tft.drawRect(1, 1, 238, 238, C_DKGRN);
    for (int k = 0; k < 3; k++) tft.drawRect(8 + k, 7 + k, 224 - 2 * k, 76 - 2 * k, C_YEL);   // box around the prayer name
    const int16_t* p = timesFor(now, 0); if (!p) return;
    static const int nxt[6] = {1, 2, 3, 4, 5, 0};
    const int16_t* q = (i == 5) ? timesFor(now, 1) : p; long a = p[i], b = (i == 5) ? (q ? q[0] : p[0]) : p[nxt[i]];
    const int W = 50, H = 56, T = 12, G = 2, CW = 20;   // same drawing as the main clock (solid segments, stroke ~ H/4.7), widened to fill the screen
    for (int r = 0; r < 2; r++) {
      String v = hhmm(r ? b : a); int y = r ? 172 : 90, x = 4;                       // x = 4 .. 236 edge to edge
      for (unsigned k = 0; k < v.length(); k++) {
        if (v[k] == ':') { segColon(x + 2, y, CW, H, T, C_CYAN, C_BG); x += CW + 6; }  // colon: same dots as the main clock
        else { segDigit(x, y, W, H, T, v[k] - '0', C_CYAN, C_BG); x += W + G; }
      }
    }
    drawNameC("to", 120, 148, 22, C_TXT);
  }
  tft.fillRect(11, 10, 218, 70, C_BG);                         // only the prayer name blinks, stretched edge to edge inside its box
  if (on) { String nm = NAMES[i]; nameStretch = true; drawName(nm, 15, 17, 56, 208, C_TXT); drawName(nm, 17, 17, 56, 208, C_TXT); nameStretch = false; }
}
bool azanTick(time_t now) {                                   // true while the takeover owns the screen
  int i = azanNow(now);
  if (i < 0) { if (azanShown) { azanShown = false; azanPhase = -1; tft.fillScreen(C_BG); lastDay = -2; fullRedraw = true; } return false; }
  int ph = (millis() / 500) & 1;
  if (!azanShown || ph != azanPhase || i != azanLast) { bool full = !azanShown || i != azanLast; azanShown = true; azanPhase = ph; azanLast = i; drawAzan(now, i, ph == 0, full); }
  return true;
}
void castTick(time_t now, struct tm* t) {
  static uint32_t lastTry = 0; uint32_t ms = millis();
  if (!anySpk() || !WiFi.isConnected() || (lastTry && ms - lastTry < 15000)) return;
  if (st.castActive) {
    if ((uint32_t)now >= st.castStart + PLAY_SECONDS) {                  // stop + restore volume on every speaker that is playing
      lastTry = ms ? ms : 1; bool left = false;
      for (int k = 0; k < SPK_MAX; k++) if (spx[k].act) { castTarget = spx[k].ip; if (castStop(spx[k].vol)) spx[k].act = 0; else left = true; }
      castTarget = nullptr;
      if ((uint32_t)now > st.castStart + PLAY_SECONDS + 300) { left = false; for (int k = 0; k < SPK_MAX; k++) spx[k].act = 0; }   // give up on an unreachable speaker
      saveCfg();
      if (!left) { st.castActive = 0; saveStore(); }
    }
    return;
  }
  const int16_t* p = timesFor(now, 0); if (!p) return;
  long nowSec = (long)t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
  static const int idx[5] = {0, 2, 3, 4, 5};
  for (int k = 0; k < 5; k++) {
    int i = idx[k]; long ev = p[i] * 60L; int key = dayKey(t) * 10 + i;
    if (nowSec >= ev && nowSec < ev + 120 && st.lastTrig != key) {
      lastTry = ms ? ms : 1; bool any = false;
      for (int q = 0; q < SPK_MAX; q++) if (spx[q].ip[0] && spx[q].on) {  // every enabled speaker
        castTarget = spx[q].ip; int8_t ov = -1; bool ok = castStartRadio(PRAYER_VOL[i], &ov);
        spx[q].act = ok; spx[q].vol = ov; any |= ok;
      }
      castTarget = nullptr; saveCfg();
      if (any) { st.lastTrig = key; st.castActive = 1; st.castStart = (uint32_t)now; saveStore(); }
      return;
    }
  }
}


#ifndef SLIM
static const char ROOT_ISRG[] PROGMEM = R"PEM(
-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----
)PEM";
static const char ROOT_DIGI_UNUSED[] PROGMEM = R"PEM(
-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)PEM";
#endif
String updMsg = "not checked yet";
String autoUpdate(bool fromBoot = false) {                      // GitHub release check; TLS is validated against pinned roots, never "insecure"
#ifdef SLIM
  return "slim build";
#else
  if (!WiFi.isConnected()) return "no wifi";
  time_t now = time(nullptr); if (now < 1700000000) return "no time yet";
  BearSSL::X509List roots; { String pa = FPSTR(ROOT_ISRG); roots.append(pa.c_str()); }   // GitHub currently chains to ISRG Root X1
  int ver = 0;
  if (cfg.lastUpd <= (uint32_t)now && (uint32_t)now - cfg.lastUpd < 6 * 3600 - 60) return String("checked recently");
  cfg.lastUpd = (uint32_t)now; saveCfg();                                  // stamp first: a crash can never cause a reboot loop
  { BearSSL::WiFiClientSecure c; c.setTrustAnchors(&roots); c.setX509Time(now); c.setBufferSizes(1024, 512); c.setTimeout(10000);
    HTTPClient http; http.useHTTP10(true); http.setTimeout(10000);
    if (!http.begin(c, String(UPDATE_BASE) + "version.txt")) return "begin failed";
    int code = http.GET();
    if (code == 200) ver = http.getString().toInt();
    http.end();
    if (code != 200) { char e[80]; c.getLastSSLError(e, sizeof e); return String("version check http ") + code + " " + e; } }
  if (ver <= FW_VERSION) return String("up to date, running ") + FW_VERSION + ", latest " + ver;
  BearSSL::WiFiClientSecure c; c.setTrustAnchors(&roots); c.setX509Time(now); c.setTimeout(20000);
  bool small = c.probeMaxFragmentLength("raw.githubusercontent.com", 443, 1024);          // server can use small TLS records?
  if (small) c.setBufferSizes(1024, 512);
  else { if (ESP.getMaxFreeBlockSize() < 19000) {
      if (!fromBoot) { delay(200); ESP.restart(); }           // heap's too fragmented right now; reboot and let the fresh-boot check retry cleanly
      return String("not enough memory for download, block ") + ESP.getMaxFreeBlockSize();
    } c.setBufferSizes(16709, 512); }
  ESPhttpUpdate.setClientTimeout(20000); ESPhttpUpdate.rebootOnUpdate(true); ESPhttpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  t_httpUpdate_return r = ESPhttpUpdate.update(c, String(UPDATE_BASE) + "latest.bin");
  return String("update to ") + ver + " failed: " + ESPhttpUpdate.getLastErrorString() + " heap " + ESP.getFreeHeap();   // on success the box reboots
#endif
}

String speakerSummary() { String o; for (int k = 0; k < SPK_MAX; k++) if (spx[k].ip[0]) o += String(spx[k].ip) + (spx[k].on ? "=on " : "=off "); return o.length() ? o : "none"; }
String txtVal(const char* t, const char* key) {                  // TXT items arrive as "k=v;k=v;..."
  String o; if (!t) return o; size_t kl = strlen(key); const char* p = t;
  while (*p) { if (!strncmp(p, key, kl) && p[kl] == '=') { const char* e = strchr(p + kl + 1, ';'); o = e ? String(p + kl + 1).substring(0, e - (p + kl + 1)) : String(p + kl + 1); return o; }
    const char* e = strchr(p, ';'); if (!e) break; p = e + 1; }
  return o;
}
MDNSResponder::hMDNSServiceQuery castQ = 0; bool mdnsOn = false;
void discoverSpk() {
  if (!castQ) return; bool changed = false; uint32_t n = MDNS.answerCount(castQ);
  for (uint32_t i = 0; i < n; i++) {
    if (!MDNS.hasAnswerIP4Address(castQ, i)) continue;
    String ip = MDNS.answerIP4Address(castQ, i, 0).toString(); const char* t = MDNS.answerTxts(castQ, i);
    long ca = txtVal(t, "ca").toInt(); bool audio = (ca & 4) && !(ca & 1);        // audio output and no video output = a speaker (video devices are never enrolled automatically)
    int k = spkFind(ip.c_str());
    if (k < 0) { for (int q = 0; q < SPK_MAX; q++) if (!spx[q].ip[0]) { k = q; break; } if (k < 0) continue;
      strlcpy(spx[k].ip, ip.c_str(), 16); spx[k].on = audio ? 1 : 0; spx[k].act = 0; spx[k].vol = -1; changed = true; }
    String fn = txtVal(t, "fn"); if (fn.length()) strlcpy(spkName[k], fn.c_str(), sizeof spkName[k]); spkVideo[k] = !audio;
  }
  if (changed) saveCfg();
}

String speakersPage() {
  String h = F("<html><head><meta name=viewport content='width=device-width'></head><body style='font-family:sans-serif;font-size:17px'><h3>Cast speakers on this Wi-Fi</h3><p>The azan plays on every speaker switched ON. New audio speakers are enrolled automatically; video devices are listed but stay OFF unless you switch them on.<p>");
  for (int k = 0; k < SPK_MAX; k++) if (spx[k].ip[0]) {
    h += String("<p><b>") + (spkName[k][0] ? spkName[k] : "(saved, not seen yet)") + "</b> " + spx[k].ip + (spkVideo[k] ? " [video device]" : "") + " : " + (spx[k].on ? "ON" : "OFF")
       + " <a href='/speakers?ip=" + spx[k].ip + "&on=" + (spx[k].on ? "0" : "1") + "'>switch " + (spx[k].on ? "off" : "on") + "</a> | <a href='/speakers?ip=" + spx[k].ip + "&del=1'>forget</a>";
  }
  h += F("<p><a href='/speakers?scan=1'>Scan again</a><p>Add by IP: <form action=/speakers><input name=add><button>Add</button></form></body></html>");
  return h;
}
void setup() {
  pinMode(BL_PIN, OUTPUT); setBacklight(bright);
  tft.init(); tft.setRotation(0); tft.invertDisplay(invOn); tft.fillScreen(C_BG);
  drawNameC("Starting...", 120, 108, 24, C_TXT);
  loadStore(); loadCfg(); if (strlen(SPEAKER_IP) && spkFind(SPEAKER_IP) < 0) { for (int k = 0; k < SPK_MAX; k++) if (!spx[k].ip[0]) { strlcpy(spx[k].ip, SPEAKER_IP, 16); spx[k].on = 1; saveCfg(); break; } } ctLoad();

  WiFi.persistent(false); WiFi.setAutoReconnect(true);
  WiFi.mode(WIFI_STA);
  bool openJoined = false;
  addNetworks();
  uint32_t t0 = millis();
  bool haveNet = strlen(WIFI_SSID_1) || strlen(WIFI_SSID_2) || strlen(WIFI_SSID_3) || strlen(WIFI_SSID_4) || st.ssid[0];
  if (!openJoined) while (haveNet && wifiMulti.run() != WL_CONNECTED && millis() - t0 < 20000) delay(250);   // no saved network at all: go straight to setup      // 20 s to find a known network, then the setup AP
  configTime(ct.tz, "pool.ntp.org", "time.google.com", "time.cloudflare.com");   // POSIX TZ string -> DST handled

  if (WiFi.isConnected()) {                             // OTA check runs here, before the web server/mDNS/cast-discovery start up and
    uint32_t tt0 = millis();                            // fragment the heap -- the firmware download needs one big contiguous block,
    while (time(nullptr) < 1700000000 && millis() - tt0 < 8000) delay(200);   // and this is the freshest the heap ever gets after boot
    updMsg = autoUpdate(true);
  }

  web.on("/", []() { web.send(200, "text/plain", String("SmallTV custom fw. IP ") + WiFi.localIP().toString() + "\n/info  /country  /inv?on=0|1  /bl?v=0-100  /rot?r=0-3  /wifi  /update (OTA)\n"); });
  web.on("/info", []() {
    time_t now = time(nullptr); struct tm t; localtime_r(&now, &t); char b[32]; strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &t);
    String o = String("firmware ") + FW_VERSION + " update: " + updMsg + "\nspeakers " + speakerSummary() + "\ncountry " + ct.name + " city " + ct.city + " method " + ct.method + " school " + ct.school + " tz " + ct.tz + "\ntime " + b + "\nssid " + WiFi.SSID() + " rssi " + WiFi.RSSI() + " ch " + WiFi.channel() + "\n";
    for (int i = 0; i < 8; i++) if (st.days[i].key) { o += String(st.days[i].key) + ":"; for (int k = 0; k < 6; k++) o += " " + hhmm(st.days[i].p[k]); o += "\n"; }
    if (now > 1700000000) { Info I = computeInfo(now, &t); if (I.ok) { o += String("next ") + NAMES[I.nextIdx] + " " + hhmm(I.nextAbs) + " in " + I.secsLeft + "s\n"; o += I.curLine + "\n"; String sq[20]; int ns = buildSeq(I, sq); o += String("cycle: ") + NAMES[I.nextIdx] + " (next)"; for (int i = 0; i < ns; i++) o += " > " + sq[i].substring(0, sq[i].indexOf('|')); o += "\n"; } }
    int hy, hm, hd; hijri(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, hy, hm, hd);
    o += String("hijri ") + hd + " " + HM[constrain(hm - 1, 0, 11)] + " " + hy + "\n";
    o += "w2 hijri " + String(tft.textWidth(String("Thu, ") + hd + " " + HM[constrain(hm - 1, 0, 11)] + " " + hy, 2)) + "\n";
    o += String("heap ") + ESP.getFreeHeap() + "\n";
    web.send(200, "text/plain", o);
  });
  web.on("/country", []() {
    if (web.hasArg("c")) {
      cfg.ctry = web.arg("c").toInt(); strlcpy(cfg.city, web.arg("city").c_str(), sizeof cfg.city); strlcpy(cfg.tz, web.arg("tz").c_str(), sizeof cfg.tz);
      cfg.method = web.arg("m").length() ? web.arg("m").toInt() : 255; cfg.jum = web.arg("j").length() ? web.arg("j").toInt() : 0; cfg.prof = web.arg("r").length() ? web.arg("r")[0] : 0; saveCfg();
      for (int i = 0; i < 8; i++) st.days[i].key = 0; saveStore();
      web.send(200, "text/html", "<html><body style='font-family:sans-serif'><h3>Saved. Rebooting and downloading prayer times...</h3></body></html>");
      delay(1500); ESP.restart();
    } else {
      String h = F("<html><head><meta name=viewport content='width=device-width'></head><body style='font-family:sans-serif;font-size:18px'><h3>Prayer times: country</h3><form action=/country><select name=c style='font-size:18px'>");
      char ln[128]; for (int i = 0; ctLine(i, ln, sizeof ln); i++) { char* e = strchr(ln, '|'); if (e) *e = 0; h += String("<option value=") + i + (i == cfg.ctry ? " selected>" : ">") + ln + "</option>"; }
      h += String("</select><p>City (blank = capital)<br><input name=city value='") + cfg.city + "'><p>Timezone override, POSIX (blank = default)<br><input name=tz value='" + cfg.tz
         + "'><p>Method override 0-23 (blank = default)<br><input name=m size=3 value='" + (cfg.method == 255 ? String("") : String(cfg.method)) + "'><p>Friday prayer: minutes after Zohor (blank = 30; Singapore uses MUIS sessions)<br><input name=j size=3 value='" + (cfg.jum ? String(cfg.jum) : String("")) + "'><p>Sunnah prayer set (blank = by country): S = Shafi'i/Hanbali, H = Hanafi, M = Maliki, J = Jafari<br><input name=r size=2 value='" + (cfg.prof ? String(cfg.prof) : String("")) + "'><p><button style='font-size:18px'>Save and reboot</button></form><p>Now: "
         + ct.name + " / " + ct.city + " / method " + ct.method + " / " + ct.tz + "</body></html>";
      web.send(200, "text/html", h);
    }
  });
  web.on("/azan", []() { azanTestIdx = constrain(web.arg("i").toInt(), 0, 5); azanTestUntil = millis() + (web.hasArg("s") ? web.arg("s").toInt() : 60) * 1000UL; web.send(200, "text/plain", "azan screen test"); });
  web.on("/autoupdate", []() { cfg.lastUpd = 0; updMsg = autoUpdate(); web.send(200, "text/plain", updMsg + "\n"); });
  web.on("/speakers", []() {
    if (web.hasArg("scan")) discoverSpk();
    if (web.hasArg("add")) { String ip = web.arg("add"); IPAddress t; if (t.fromString(ip) && spkFind(ip.c_str()) < 0) for (int q = 0; q < SPK_MAX; q++) if (!spx[q].ip[0]) { strlcpy(spx[q].ip, ip.c_str(), 16); spx[q].on = 1; spx[q].vol = -1; saveCfg(); break; } }
    if (web.hasArg("ip")) { int k = spkFind(web.arg("ip").c_str()); if (k >= 0) { if (web.hasArg("del")) { memset(&spx[k], 0, sizeof spx[k]); spkName[k][0] = 0; spkVideo[k] = false; } else if (web.hasArg("on")) spx[k].on = web.arg("on") == "1"; saveCfg(); } }
    web.send(200, "text/html", speakersPage());
  });
  web.on("/cast/start", []() { int8_t ov = -1; float v = web.hasArg("v") ? web.arg("v").toInt() / 100.0f : 0.20f; bool ok = castStartRadio(v, &ov);
    if (ok) { st.castActive = 1; st.origVol = ov; st.castStart = (uint32_t)time(nullptr); saveStore(); }
    web.send(200, "text/plain", String(ok ? "started" : "failed") + " orig=" + ov + " " + castLog + "\n"); });
  web.on("/cast/stop", []() { bool ok = castStop(st.origVol); if (ok) { st.castActive = 0; saveStore(); } web.send(200, "text/plain", String(ok ? "stopped" : "failed") + " " + castLog + "\n"); });
  web.on("/cast/status", []() { bool ok = castOpen(); String o = ok ? "" : "connect failed"; if (ok) { CastSt c = castStatus(4000); o = String("vol ") + c.vol + " muted " + c.muted + " app " + c.app; castClose(); }
    web.send(200, "text/plain", o + "\nactive " + st.castActive + " origVol " + st.origVol + "\n"); });
  web.on("/inv", []() { invOn = web.arg("on") != "0"; tft.invertDisplay(invOn); web.send(200, "text/plain", "ok"); });
  web.on("/bl", []() { setBacklight(web.arg("v").toInt()); web.send(200, "text/plain", "ok"); });
  web.on("/rot", []() { tft.setRotation(web.arg("r").toInt() & 3); tft.fillScreen(C_BG); lastDay = -2; fullRedraw = true; web.send(200, "text/plain", "ok"); });
  web.on("/wifi", []() {
    if (web.hasArg("s")) {
      strlcpy(st.ssid, web.arg("s").c_str(), sizeof st.ssid); strlcpy(st.pass, web.arg("p").c_str(), sizeof st.pass); saveStore();
      web.send(200, "text/html", "<html><body style='font-family:sans-serif'><h3>Saved. Rebooting and connecting...</h3></body></html>");
      delay(1500); ESP.restart();
    } else web.send(200, "text/html", wifiPage());
  });
  web.onNotFound([]() { web.sendHeader("Location", "http://192.168.4.1/wifi"); web.send(302, "text/plain", ""); });
  updater.setup(&web);                               // /update, same form as stock
  web.begin();

  if (!WiFi.isConnected()) startSetup();
  else tft.fillScreen(C_BG);
}

void loop() {
  web.handleClient();
  uint32_t ms = millis();
  if (apOn) {
    dns.processNextRequest();
    if (WiFi.isConnected()) stopSetup();
    else if (ms - lastWifiTry > 30000) { lastWifiTry = ms; wifiMulti.run(); }   // keep trying known networks in background
    return;
  }
  if (!WiFi.isConnected()) {
    if (ms - lastWifiTry > 8000) { lastWifiTry = ms; wifiMulti.run(); }
    static uint32_t offSince = 0; if (!offSince) offSince = ms;
    if (ms - offSince > 45000) { offSince = 0; startSetup(); return; }   // lost network for 45 s -> offer setup
  }

  time_t now = time(nullptr);
  if (now < 1700000000) return;                      // wait for NTP
  if (ms - lastDraw < 200) return;
  lastDraw = ms;
  if (azanTick(now)) { struct tm tz; localtime_r(&now, &tz); castTick(now, &tz); return; }   // cast timer must keep running
  struct tm t; localtime_r(&now, &t);
  if (t.tm_sec == lastSec) { if (stripKey() != lastStrip) drawStrip(); return; }
  lastSec = t.tm_sec;

  ensureDays(now, ms);
  if (WiFi.isConnected() && !mdnsOn) { mdnsOn = MDNS.begin("smalltv"); if (mdnsOn) castQ = MDNS.installServiceQuery("googlecast", "tcp", [](const MDNSResponder::MDNSServiceInfo&, MDNSResponder::AnswerType, bool) {}); }
  if (mdnsOn) { MDNS.update(); static uint32_t nextScan = 20000; if ((int32_t)(ms - nextScan) >= 0) { nextScan = ms + 60000; discoverSpk(); } }
  { static uint32_t nextSave = 0, nextUpd = 120000; // remember the network we joined (survives updating to a build without built-in networks)
    if (WiFi.isConnected() && (int32_t)(ms - nextSave) >= 0) { nextSave = ms + 60000; String ss = WiFi.SSID(), pw = WiFi.psk();
      if (ss.length() && (ss != st.ssid || pw != st.pass)) { strlcpy(st.ssid, ss.c_str(), sizeof st.ssid); strlcpy(st.pass, pw.c_str(), sizeof st.pass); saveStore(); } }
    if (WiFi.isConnected() && !st.castActive && (int32_t)(ms - nextUpd) >= 0) { nextUpd = ms + 6UL * 3600 * 1000; updMsg = autoUpdate(); } }
  castTick(now, &t);

  if (t.tm_mday != lastDay) { drawHeader(&t); lastDay = t.tm_mday; }
  drawClock(&t, fullRedraw);
  drawNext(now, &t, fullRedraw);
  if (fullRedraw) { lastStrip = "\x01"; fullRedraw = false; }
  if (stripKey() != lastStrip) drawStrip();
}
