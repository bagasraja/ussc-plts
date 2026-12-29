# PLTS Off-Grid, Smart Gazebo & Cuaca

Sistem panel surya off-grid untuk Smart Gazebo, stop kontak USB, dan inverter, dengan pemantauan lewat web. Unesa Smart Sustainability Campus, Surabaya.

**Dashboard:** https://ussc.plts.raraja.web.id/

**Link Dokumentasi Google Drive:** https://drive.google.com/drive/folders/1Bcvqg-_7uC889258Mgybkc7AixI2M2T4?usp=sharing

**Link Dokumentasi Video:** https://youtube.com/shorts/Ul_SIO0HM7o

> Panduan ini untuk siapa pun yang melakukan perawatan. Kontak penanggung jawab: **Direktorat Unesa Smart Sustainability Campus**

## Keselamatan lebih dulu

- **Urutan melepas SCC: putus PV dulu, baru baterai. Memasang: baterai dulu, baru PV.**
- Baterai LiFePO4 bisa mengeluarkan arus sangat besar. Matikan baterai sebelum menyentuh kabel.
- Keluaran inverter adalah listrik AC tegangan tinggi. Matikan inverter sebelum membuka sambungannya.
- Jangan pakai alat atau perhiasan logam yang bisa menghubungkan kutub baterai.
- Setelan SCC harus **LiFePO4**, equalisasi mati. Cocokkan dengan datasheet baterai.
- Daya pada saat inverter dan USB Port standby dan idle sekitar 10W *±* termasuk daya untuk esp32 dan sensor lainnya

## Komponen
**Code yang di gunakan di esp32 bisa dilihat di main.cpp**
| Bagian | Keterangan |
|---|---|
| Panel surya | 200 Wp |
| Baterai | LiFePO4 (12,8 V), 45 Ah |
| Kontroler | ESP32 |
| Sensor | INA226 + shunt 50 A, low-side di jalur negatif baterai |
| Lampu PJU | Diredupkan MOSFET (PWM) |
| Relay 2 kanal yang digunakan | USB charger dan inverter |

## Sambungan pin ESP32

| Pin | Fungsi |
|---|---|
| GPIO 21 / 22 | SDA / SCL ke INA226 |
| GPIO 14 | PWM ke MOSFET lampu |
| GPIO 25 | Relay USB charger |
| GPIO 26 | Relay inverter |

Sensor: `Baterai (−) — shunt — negatif sistem`. Semua beban dan SCC harus tersambung setelah shunt. VBUS INA226 ke baterai (+).

## Cara kerja otomatis

| Jam (WIB) | Lampu | Inverter |
|---|---|---|
| 05:00–06:00 | 20% | boleh nyala |
| 06:00–17:00 | mati | boleh nyala |
| 17:00–20:00 | 75% | boleh nyala |
| 20:00–21:00 | 20% | boleh nyala |
| 21:00–05:00 | 20% | mati |

Proteksi tegangan rendah (beban diputus setelah 5 detik di bawah batas):

| Beban | Putus | Nyambung lagi |
|---|---|---|
| Inverter | 12,0 V | 12,6 V |
| USB charger | 11,8 V | 12,2 V |
| Lampu | 11,6 V | 11,8 V |

ESP32 restart otomatis setiap hari pukul 23:59.

## Memakai dashboard

- **Daya/arus bersih baterai**: selisih antara masukan SCC dan beban. Bukan total produksi PV atau total beban.
- **Kontrol manual** meminta kode rahasia (minta ke penanggung jawab). Manual kembali otomatis setelah 60 menit.
- **Jam uji jadwal**: mengetes jadwal tanpa menunggu jamnya.
- Kotak merah **offline**: angka yang tampil adalah data lama.

## Pemecahan masalah

| Gejala | Yang dicek |
|---|---|
| Dashboard offline | ESP32 menyala? Wi-Fi tersedia? Buka Serial Monitor (115200). |
| Wi-Fi gagal | Password berubah, atau MAC ESP32 belum terdaftar (dicetak di Serial). |
| `[MQTT] Gagal` | Jaringan memblokir port 8883. |
| INA226 offline | Kabel SDA/SCL, VCC, GND. |
| Lampu tidak menyala | Lihat alasan di kartu Status PJU: jadwal, proteksi baterai, sensor, atau manual. |
| Beban mati sendiri | Tegangan baterai di bawah batas. Cek PV dan SCC. |
| Arah diisi/dipakai terbalik | Tukar IN+ dan IN−, atau hapus tanda minus di `getCurrent_A()`. |
| Perintah ditolak | Kode rahasia salah, atau jam HP selisih lebih dari 2 menit. |
| Sering restart | Alasan tampil di Serial dan di bawah grafik energi. `brownout` berarti catu daya ESP32 kurang. |
| Tegangan beda dengan multimeter | Ukur di kutub baterai, lalu cek kabel dan sambungan. |

## Mengubah dan mengunggah kode

Isi repo:
- `index.html` — dashboard (GitHub Pages)
- `CNAME` — domain (DNS di Cloudflare, CNAME ke GitHub Pages)
- `src/main.cpp` — firmware ESP32

Firmware memakai PlatformIO/Arduino dengan **core ESP32 **, library `INA226_WE` dan `PubSubClient`.

Password **sengaja tidak disimpan di repo**. Sebelum upload, isi di `src/main.cpp`: `MAC_PASSWORD`, `EAP_IDENTITY`, `EAP_USERNAME`, `EAP_PASSWORD`, dan `CMD_SECRET` (minimal 8 karakter). `VPS_API_KEY` hanya perlu jika `VPS_INGEST_ENABLE` diaktifkan. Jangan commit isinya.

Data dikirim lewat broker publik `broker.emqx.io`, topik dasar `plts-pju-ussc-01`. Siapa pun bisa membaca data tersebut; perintah kontrol dilindungi kode rahasia.
