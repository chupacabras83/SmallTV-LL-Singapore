# SmallTV LL Singapore

Standalone prayer-time clock firmware for the **GeekMagic SmallTV-Ultra** (ESP8266, 240x240 ST7789). Once set up it runs by itself, with no PC or phone.

**Where to buy the hardware:** [GeekMagic SmallTV-Ultra on AliExpress](https://www.aliexpress.com/item/1005007937948865.html)

![Main screen](images/screen-main.jpg)

*Main screen in Singapore mode: flag with the country name under it, MUIS and the Hijri date, clock, current prayer, rolling green box, Wi-Fi box. The Wi-Fi name and IP are blurred in this public copy.*

![First-run setup screen](images/screen-setup.jpg)

*First-run setup screen (an earlier build; newer builds use larger text).*

![Azan screen](images/screen-azan.jpg)

*Azan screen shown while the prayer time plays: the prayer name in a yellow box, then the start time, "to", and the end time.*

The green box cycles through every period, 5 seconds each (photos of a real box, 14 frames of one full cycle, left to right, top to bottom; Singapore):

![Green box rotation](images/screen-rotation.jpg)

*Six frames, 5 seconds apart: the green box rolls from the next prayer with its countdown (Subuh) through Witr, Tahajjud, Syuruk, Dhuha and Zohor while the clock runs. The Wi-Fi box is blurred in this public copy.*

## Speakers (azan on every speaker on the Wi-Fi)
The box scans its Wi-Fi for Google Cast speakers (mDNS `_googlecast._tcp`) every minute. Up to 24 speakers are remembered. New **audio-only** speakers are switched **ON** automatically; devices that report video output are listed but stay **OFF** until you switch them on. At each prayer time the box starts the radio stream on every speaker that is ON, at the prayer's volume, then stops and restores each speaker's previous volume.
Manage them at `http://<box-ip>/speakers` (scan, switch on/off, forget, add by IP).

The box cannot give a speaker your Wi-Fi name and password: a speaker must already be on the same Wi-Fi (set it up once with its own app, for example Google Home or Mi Home), after which the box finds it by itself.

## Automatic updates
Every box checks `releases/version.txt` in this repo at start-up and every 6 hours. If the number is higher than its own, it downloads `releases/latest.bin` and installs it, then reboots. The download is over HTTPS, checked against pinned GitHub root certificates (never "insecure"), and the Wi-Fi network and speaker are remembered across the update. Check now: `http://<box-ip>/autoupdate`. To release: `./publish.sh <new version number> "what changed"` (maintainer).

## What each row of the screen means
From top to bottom:
1. **Header:** the country flag with its name under it, the governing Islamic body (MUIS for Singapore), the Hijri date, and the Gregorian date in yellow.
2. **Big clock:** hours and minutes in white, seconds in red.
3. **Brown box = the CURRENT prayer period:** its name and the time it runs *from* and *to* (for example `ISYAK 20:19-05:36`). The end time is the minute before the next period starts.
4. **Green box = the NEXT prayer and all the other prayer times coming up.** It rolls every 5 seconds in one full cycle and never goes back and forth. It starts with the **next prayer** (its name, its time, and a live countdown in brackets, hours:minutes:seconds, turning red in the last 2 minutes). It then shows each following period in time order with its from-to range (Subuh > Syuruk > Dhuha > Qabliyah Zohor > Zohor > Ba'diyah Zohor > Asar > Maghrib > Ba'diyah Maghrib > Isyak > Ba'diyah Isyak > Witr > Tahajjud > Qabliyah Subuh, for the default set below), and starts again from the next prayer.
5. **Blue box:** the Wi-Fi network name and band, the box's IP address and port, and a solid signal-strength fan.

During azan the whole screen changes to the azan screen (see below).

## Sunnah prayers and Friday prayer in the green box
The green box cycle now includes the sunnah prayers (rawatib, "qabliyah" = before the fard prayer, "ba'diyah" = after it) and, on Fridays, the Friday prayer. A two-word name is split over two lines, one word above the other, stretched to the full width before the time. Each sunnah item shows the whole time window of its related prayer (it is prayed within that prayer's time).

Which set is shown depends on the country's school of thought (change it at `/country`, field "Sunnah prayer set"):

| Set | Used for | Shown | Rakaat (as given by the sources) |
|---|---|---|---|
| **S** Shafi'i / Hanbali | most countries, incl. Singapore, Malaysia, Indonesia, Saudi Arabia, Gulf, Egypt, East Africa, Europe, Americas | Qabliyah Subuh, Qabliyah Zohor, Ba'diyah Zohor, Ba'diyah Maghrib, Ba'diyah Isyak | 10 emphasised: 2 before Subuh, 2 before + 2 after Zohor, 2 after Maghrib, 2 after Isyak |
| **H** Hanafi | Pakistan, India, Bangladesh, Afghanistan, Turkey, Kazakhstan, Uzbekistan, Russia | same names as S | 12 emphasised: as S but **4** before Zohor |
| **M** Maliki | Morocco, Algeria, Tunisia, Libya, Sudan, Nigeria, Senegal | Qabliyah Subuh only | I could not confirm the Maliki count from the sources I found, so only the 2 rakaat before Subuh, which all schools agree on, are shown |
| **J** Jafari | Iran | Nafilah Subuh, Zohor, Asar, Maghrib, Isyak | 34 daily nafila: 2 Fajr, 8 Zuhr, 8 Asr, 4 Maghrib, 2 (sitting, counted as 1) after Isha, and the 11-rakaat night prayer |

Not shown (non-emphasised, ghairu mu'akkadah): the extra 2 rakaat before/after Zohor, 4 before Asar, 2 before Maghrib, 2 before Isyak. The country-to-set mapping is a default; mixed countries (for example Egypt, Iraq, Europe) can be switched at `/country`.

**Friday prayer** (Fridays only, after Zohor in the cycle):
- Singapore: "Jumaat Sesi 1" at Zohor time and "Jumaat Sesi 2" from 14:00, as on the [MUIS Friday prayers page](https://www.muis.gov.sg/community/mosque/friday-prayers/) (session 1 is given there as "Zohor", session 2 as "From 2:00 PM").
- Other countries: Zohor + a number of minutes, **default 30**, changeable at `/country` ("Friday prayer: minutes after Zohor"). Each mosque sets its own time, so adjust it to yours. Malaysia, Brunei and Indonesia show the name "Jumaat", the rest "Jumuah".

Sources used for the rakaat and school differences: [islamweb fatwa on the number of rawatib](https://islamweb.net/en/fatwa/84719/number-of-rawaatib-prayers), [islamqa.org (Shafi'i fiqh)](https://islamqa.org/shafii/shafiifiqh/30058/how-many-rakahs-are-fard-or-sunnah-in-the-five-daily-prayers/), [Seekersguidance on the order of sunnah prayers](https://seekersguidance.org/answers/shafii-fiqh/order-of-sunnah-prayers-in-shafii-school/), [WikiShia on nafila prayers](https://en.wikishia.net/view/Nafila_prayer). These are general references, not a fatwa for your situation.

## What it does
- Big 7-segment clock with red seconds, Gregorian date, Hijri date (tabular calendar, can differ from local moon-sighting by a day).
- **Azan screen:** at prayer time the whole screen switches to a dark-green-bordered display: the prayer name blinking in white inside a yellow box, then the start time, "to", and the end time in cyan. Try it any time: `http://<box-ip>/azan?i=3&s=60` (0 Subuh, 2 Zohor, 3 Asar, 4 Maghrib, 5 Isyak).
- Optional: starts a radio stream on a Google Cast speaker at prayer time (per-prayer volume), then stops and restores the volume (`SPEAKER_IP` in `secrets.h`).
- Over-the-air updates at `http://<box-ip>/update`.

## Supported countries (50)
Singapore uses the official MUIS data (data.gov.sg). Every other country uses the [Aladhan](https://aladhan.com) API with that country's method. Choose the country at `http://<box-ip>/country`; city, timezone (POSIX string, so daylight saving works) and method can be overridden there.

| Country | Default city | Body shown | Aladhan method | Asr |
|---|---|---|---|---|
| Singapore | Singapore | MUIS | 11 | Shafi’i / standard |
| Malaysia | Kuala Lumpur | JAKIM | 17 | Shafi’i / standard |
| Brunei | Bandar Seri Begawan | MORA | 17 | Shafi’i / standard |
| Indonesia | Jakarta | KEMENAG | 20 | Shafi’i / standard |
| Thailand | Bangkok | CICOT | 3 | Shafi’i / standard |
| Philippines | Manila | NCMF | 3 | Shafi’i / standard |
| Pakistan | Islamabad | UISK | 1 | Hanafi |
| India | New Delhi | CWC | 1 | Hanafi |
| Bangladesh | Dhaka | IFB | 1 | Hanafi |
| Sri Lanka | Colombo | MMRCA | 1 | Shafi’i / standard |
| Maldives | Male | MIA | 3 | Shafi’i / standard |
| Afghanistan | Kabul | MORA | 1 | Hanafi |
| Iran | Tehran | UTIGP | 7 | Shafi’i / standard |
| Iraq | Baghdad | MWL | 3 | Shafi’i / standard |
| Saudi Arabia | Makkah | UAQ | 4 | Shafi’i / standard |
| United Arab Emirates | Dubai | GAIAE | 16 | Shafi’i / standard |
| Qatar | Doha | MOEIA | 10 | Shafi’i / standard |
| Kuwait | Kuwait City | MAWQAF | 9 | Shafi’i / standard |
| Bahrain | Manama | SCIA | 8 | Shafi’i / standard |
| Oman | Muscat | MARA | 8 | Shafi’i / standard |
| Yemen | Sanaa | MWL | 8 | Shafi’i / standard |
| Jordan | Amman | MOAWQ | 23 | Shafi’i / standard |
| Lebanon | Beirut | MWL | 3 | Shafi’i / standard |
| Syria | Damascus | MWL | 3 | Shafi’i / standard |
| Egypt | Cairo | EGAS | 5 | Shafi’i / standard |
| Libya | Tripoli | MWL | 3 | Shafi’i / standard |
| Tunisia | Tunis | MRA | 18 | Shafi’i / standard |
| Algeria | Algiers | MARA | 19 | Shafi’i / standard |
| Morocco | Rabat | MHAI | 21 | Shafi’i / standard |
| Sudan | Khartoum | EGAS | 5 | Shafi’i / standard |
| Turkey | Ankara | DIYANET | 13 | Shafi’i / standard |
| Russia | Moscow | DUM | 14 | Shafi’i / standard |
| Kazakhstan | Astana | DUMK | 3 | Hanafi |
| Uzbekistan | Tashkent | MWL | 3 | Hanafi |
| United Kingdom | London | MWL | 3 | Shafi’i / standard |
| France | Paris | UOIF | 12 | Shafi’i / standard |
| Germany | Berlin | MWL | 3 | Shafi’i / standard |
| Netherlands | Amsterdam | MWL | 3 | Shafi’i / standard |
| Belgium | Brussels | MWL | 3 | Shafi’i / standard |
| Spain | Madrid | MWL | 3 | Shafi’i / standard |
| Italy | Rome | MWL | 3 | Shafi’i / standard |
| Portugal | Lisbon | CIL | 22 | Shafi’i / standard |
| United States | Washington | ISNA | 2 | Shafi’i / standard |
| Canada | Ottawa | ISNA | 2 | Shafi’i / standard |
| Australia | Canberra | MWL | 3 | Shafi’i / standard |
| New Zealand | Wellington | MWL | 3 | Shafi’i / standard |
| South Africa | Pretoria | MWL | 3 | Shafi’i / standard |
| Nigeria | Abuja | MWL | 3 | Shafi’i / standard |
| Kenya | Nairobi | MWL | 3 | Shafi’i / standard |
| Senegal | Dakar | MWL | 3 | Shafi’i / standard |

Notes: where a country has no national body in Aladhan, the abbreviation is the institution behind the calculation method used (MWL = Muslim World League, ISNA, UAQ = Umm al-Qura, EGAS = Egyptian General Authority of Survey, UISK = University of Islamic Sciences Karachi). Flags are small drawn approximations, not exact artwork. High-latitude rules are not handled. Check times against your local mosque.

## First-time setup (this public build has no Wi-Fi inside)
1. Flash `releases/SmallTV-LL-Singapore-v29.bin`: through the stock web updater (`http://<box-ip>/update`) or esptool at address 0.
2. Power on. With no saved network the box goes **straight to setup**: it opens an **open Wi-Fi network named `SmallTV-Setup`** and shows the instructions and `192.168.4.1` on the screen.
3. Join `SmallTV-Setup` with your phone. The setup page opens (or browse to `http://192.168.4.1/wifi`). Pick your network from the scan list, type the password, save.
4. The box reboots and from then on, at every power-up, looks for **your** network for **20 seconds** and joins it. If it cannot find it in 20 seconds it opens `SmallTV-Setup` again and shows the IP on the TV so you can pick a Wi-Fi again.
5. The screen shows the box's IP and port. Open `http://<ip>/country` to choose your country.

The ESP8266 supports **2.4 GHz only**.

## Build
```
cd firmware
cp src/secrets.example.h src/secrets.h   # optional built-in networks / speaker IP
pio run
```
`secrets.h` is git-ignored.

## Back to stock
Flash the stock GeekMagic firmware through the same `/update` page.
