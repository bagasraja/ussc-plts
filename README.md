# PLTS Off-Grid, Smart Gazebo & Cuaca

Sistem pembangkit listrik tenaga surya (PLTS) off-grid untuk Smart Gazebo yang menyuplai lampu penerangan, stop kontak USB, dan inverter, serta dilengkapi pemantauan berbasis web. Unesa Smart Sustainability Campus, Surabaya.

**Dashboard:** https://ussc.plts.raraja.web.id/

**Dokumentasi Google Drive:** (belum tersedia)

**Dokumentasi Video:** (belum tersedia)

> Panduan ini disusun bagi petugas yang melaksanakan perawatan sistem. Penanggung jawab: **Direktorat Unesa Smart Sustainability Campus**

## Keselamatan Kerja

Mohon membaca bagian ini sebelum melakukan pekerjaan apa pun.

- **Urutan pelepasan SCC: putuskan panel surya (PV) terlebih dahulu, kemudian baterai. Urutan pemasangan: sambungkan baterai terlebih dahulu, kemudian PV.**
- Baterai LiFePO4 dapat mengeluarkan arus yang sangat besar. Putuskan sambungan baterai sebelum menyentuh kabel.
- Keluaran inverter merupakan listrik AC bertegangan tinggi. Matikan inverter sebelum membuka sambungannya.
- Hindari penggunaan alat atau perhiasan logam yang dapat menghubungkan kedua kutub baterai.
- SCC yang terpasang (PWM) hanya memiliki profil aki timbal. Gunakan jenis **b01** dengan tegangan float **13,8 V**, dan jangan memilih b03. Disarankan menggantinya dengan SCC yang mendukung LiFePO4.
- Konsumsi daya saat inverter dan port USB dalam keadaan siaga, termasuk ESP32 dan sensor, sekitar **±10 W**.

## Komponen

Kode program ESP32 dapat dilihat pada berkas `src/main.cpp`.

| Bagian | Keterangan |
|---|---|
| Panel surya | 200 Wp |
| Baterai | LiFePO4 (12,8 V), 45 Ah |
| Pengendali | ESP32 |
| Sensor | INA226 dan shunt 50 A, dipasang pada jalur negatif baterai (*low-side*) |
| Lampu penerangan | Kecerahan diatur melalui MOSFET (PWM) |
| Relay 2 kanal | Pengisi daya USB dan inverter |

## Sambungan Pin ESP32

| Pin | Fungsi |
|---|---|
| GPIO 21 / 22 | SDA / SCL menuju INA226 |
| GPIO 14 | PWM menuju MOSFET lampu |
| GPIO 25 | Relay pengisi daya USB |
| GPIO 26 | Relay inverter |

Jalur sensor: `Baterai (−) — shunt — negatif sistem`. Seluruh beban dan SCC harus tersambung setelah shunt. Pin VBUS INA226 disambungkan ke kutub positif baterai.

## Jadwal Otomatis

| Waktu (WIB) | Lampu | Inverter |
|---|---|---|
| 05.00–06.00 | 20% | Diizinkan menyala |
| 06.00–17.00 | Mati | Diizinkan menyala |
| 17.00–20.00 | 75% | Diizinkan menyala |
| 20.00–21.00 | 20% | Diizinkan menyala |
| 21.00–05.00 | 20% | Dimatikan |

### Proteksi Tegangan Rendah

Beban diputus apabila tegangan berada di bawah batas selama 5 detik.

| Beban | Tegangan putus | Tegangan tersambung kembali |
|---|---|---|
| Inverter | 12,0 V | 12,6 V |
| Pengisi daya USB | 11,8 V | 12,2 V |
| Lampu | 11,6 V | 11,8 V |

ESP32 memulai ulang secara otomatis setiap hari pukul 23.59 WIB.

## Penggunaan Dashboard

- **Daya dan arus bersih baterai** merupakan selisih antara pasokan SCC dan pemakaian beban, bukan total produksi panel atau total beban.
- **Kontrol manual** memerlukan kode rahasia yang dapat diminta kepada penanggung jawab. Sistem kembali ke mode otomatis setelah 60 menit.
- **Jam uji jadwal** digunakan untuk menguji jadwal tanpa menunggu waktu sebenarnya.
- Kotak merah bertanda **offline** menunjukkan bahwa data yang tampil merupakan data lama.

## Pemecahan Masalah

| Gejala | Hal yang perlu diperiksa |
|---|---|
| Dashboard offline | Pastikan ESP32 menyala dan Wi-Fi tersedia. Periksa Serial Monitor (115200). |
| Wi-Fi gagal tersambung | Kata sandi mungkin berubah, atau alamat MAC ESP32 belum terdaftar. |
| Muncul `[MQTT] Gagal` | Jaringan mungkin memblokir port 8883. |
| INA226 offline | Periksa kabel SDA, SCL, VCC, dan GND. |
| Lampu tidak menyala | Lihat keterangan pada kartu Status PJU. |
| Beban mati dengan sendirinya | Tegangan baterai di bawah batas. Periksa PV dan SCC. |
| Arah pengisian terbalik | Tukar IN+ dan IN−, atau hapus tanda minus pada `getCurrent_A()`. |
| Perintah ditolak | Kode rahasia salah, atau jam perangkat pengguna berselisih lebih dari 2 menit. |
| ESP32 sering memulai ulang | Lihat penyebabnya pada Serial Monitor atau di bawah grafik energi. |
| Tegangan berbeda dengan multimeter | Ukur langsung pada kutub baterai, lalu periksa kabel dan sambungan. |

## Pengubahan dan Pengunggahan Kode

Isi repositori:

- `index.html`: dashboard (GitHub Pages)
- `CNAME`: nama domain (DNS dikelola di Cloudflare)
- `src/main.cpp`: firmware ESP32

Firmware dikembangkan dengan PlatformIO/Arduino menggunakan **ESP32 core 3.x**, serta pustaka `INA226_WE` dan `PubSubClient`.

Kata sandi **sengaja tidak disimpan di repositori**. Sebelum mengunggah, lengkapi `MAC_PASSWORD`, `EAP_IDENTITY`, `EAP_USERNAME`, `EAP_PASSWORD`, dan `CMD_SECRET` (minimal 8 karakter) pada `src/main.cpp`. `VPS_API_KEY` hanya diperlukan apabila `VPS_INGEST_ENABLE` diaktifkan. Mohon tidak menyimpan isian tersebut ke repositori.

Data dikirim melalui broker publik `broker.emqx.io` dengan topik dasar `plts-pju-ussc-01`. Data tersebut dapat dibaca oleh siapa pun, sedangkan perintah kontrol dilindungi kode rahasia.
