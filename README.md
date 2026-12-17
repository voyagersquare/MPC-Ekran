# MPC-Ekran

Dodatni ekran + dodirne kontrole za **Akai Professional MPC Sample** (firmware **v1.4+**) na Android tabletu ili telefonu preko **USB-C** kabela.

Testirano za **Xiaomi Pad SE 8.7** (vodoravno/tablet) i **Xiaomi 17T Pro** (okomito i vodoravno), ali radi na svakom Androidu 8+ koji podržava USB-C mrežnu vezu MPC Samplea (`192.168.155.1`).

---

## Što uključuje

1. **Zrcaljenje ekrana (320×240 → cijeli zaslon)** — oštar *pixel-perfect* prikaz bez zamućenja (ili opcija *Glatko*), čita se izravno iz DRM memorije bez utjecaja na zvuk.
2. **Dodirne kontrole (samo ono najbitnije):**
   - **B1, B2, B3** iznad ekrana (podržavaju i kratki klik i držanje)
   - **Enkoder** — rotirajući kotačić + `◀` / `▶` koraci + `PUSH` klik (a možete i **povlačiti prstom izravno po slici ekrana** za okretanje enkodera te **tapnuti ekran** za klik)
   - **K1, K2, K3** — rotacijski regulatori povlačenjem gore/dolje (`0–127`)
   - **Fader** — okomiti klizač na tabletu / vodoravni na telefonu (`0–127`)
   - Tipka **Kontrole** jednim dodirom sakriva sve kontrole za čisti prikaz preko cijelog ekrana.
3. **Dva načina prikaza:**
   - **Android aplikacija (`dist/MPC-Ekran-v1.0.apk`)** — automatski veže promet na USB-C Ethernet sučelje pa **Wi-Fi i mobilni podaci mogu ostati uključeni**, drži zaslon upaljenim i otvara puni zaslon.
   - **Ugrađeno web sučelje (`http://192.168.155.1:7420`)** — radi odmah u Chromeu bez instalacije APK-a.

---

## Sigurnost

- **Ništa se ne zapisuje u tvorničku memoriju MPC Samplea.**
- Sve se pokreće s microSD kartice u privremeni RAM (`/run/mpc-ekran`).
- Ako bilo što pođe po krivu prilikom pokretanja, skripta automatski uklanja privremenu konfiguraciju i vraća tvornički `ac50.service`.
- Kad izvadite microSD karticu i ponovno uključite MPC Sample, uređaj je **100% tvornički**.

---

## Upute za postavljanje (korak po korak)

### Korak 1: Uključi Developer Mode na MPC Sampleu (jednokratno)
1. Pokreni MPC Sample **bez** SD kartice (firmware **v1.4**).
2. Drži **SHIFT** i pritisni **PAD 8 (MIDI CONFIG)**.
3. Otvori **Settings** (tipka **B2**) i pronađi **DEV ENHANCEMENTS (BETA)**.
4. Uključi **Dev Enhancements (Beta)** → **On**, a zatim **Developer Mode** → **On** (potvrdi upozorenja s **B3 / OK**).
5. **Uredno ugasi** MPC Sample tipkom za napajanje (**Yes**) kako bi spremio postavku.

### Korak 2: Pripremi microSD karticu
1. Raspakiraj [`dist/mpc-ekran-sd-card.zip`](dist/mpc-ekran-sd-card.zip).
2. Kopiraj `autorun.sh` i mapu `mpc-ekran/` u **glavni (root) direktorij** microSD kartice (exFAT / FAT32), tako da na kartici bude:
   ```text
   /autorun.sh
   /mpc-ekran/boot-worker.sh
   /mpc-ekran/libmpc_ekran.so
   /mpc-ekran/mpc-ekran-standalone
   /mpc-ekran/SHA256SUMS
   ```
3. Sigurno izbaci karticu, umetni je u MPC Sample i uključi uređaj.
4. Na zaslonu MPC Samplea pojavit će se upit *"Autorun script... Do you want to run it now?"* → pritisni **Yes**.
   *(MPC će kratko ponovno pokrenuti sučelje s učitanim MPC-Ekran modulom.)*

### Korak 3: Instaliraj Android aplikaciju (ili otvori Chrome)
- **Opcija A — Android aplikacija (preporučeno):**
  1. Prebaci [`dist/MPC-Ekran-v1.0.apk`](dist/MPC-Ekran-v1.0.apk) na svoj **Xiaomi Pad SE 8.7** / **Xiaomi 17T Pro** i instaliraj ga (dopusti instalaciju iz nepoznatih izvora).
  2. Spoji MPC Sample i Xiaomi uređaj **USB-C podatkovnim kabelom**.
  3. Otvori aplikaciju **MPC Ekran** — slika i kontrole povezuju se automatski!
- **Opcija B — Direktno u Chromeu (bez instalacije APK-a):**
  1. Spoji MPC Sample USB-C kabelom (po potrebi privremeno ugasi Wi-Fi ako Chrome ne usmjeri lokalnu adresu na USB).
  2. Otvori `http://192.168.155.1:7420`.

---

## Struktura projekta i kompajliranje iz koda

```text
mpc-daemon/   # ARM64 C modul za MPC Sample (DRM capture, PNG enkoder, ALSA MIDI hook, HTTP server, Web UI)
android-app/  # Nativna Android aplikacija (Java, Android SDK 35, USB Ethernet binding)
dist/         # Gotovi paketi spremni za korištenje (mpc-ekran-sd-card.zip i MPC-Ekran-v1.0.apk)
```

### Ponovno kompajliranje (Linux)
```bash
# 1. ARM64 modul + SD ZIP paket (zahtijeva gcc-aarch64-linux-gnu)
make -C mpc-daemon all

# 2. Android APK (zahtijeva Android SDK 35)
./android-app/build-apk.sh
```

### Lokalni demo način rada (bez MPC hardvera)
```bash
MPC_EKRAN_DEMO=1 ./mpc-daemon/build/mpc-ekran-host 7420
# Zatim otvori http://127.0.0.1:7420
```
