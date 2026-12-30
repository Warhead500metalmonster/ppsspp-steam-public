<p align="center">
  <img src="docs/steam/hero.png" width="100%" alt="PPSSPP Steam: Steam arkadaşlarınla PSP çok oyunculu">
</p>

<h3 align="center">PSP oyunlarını arkadaşınla internetten, yan yanaymışsınız gibi oyna.</h3>

<p align="center">
  <a href="../../releases/latest"><img alt="Son sürüm" src="https://img.shields.io/github/v/release/Warhead500metalmonster/ppsspp-steam-public?style=for-the-badge&label=s%C3%BCr%C3%BCm&color=2a8db5&labelColor=0b2438"></a>
  <img alt="Durum: geliştiriliyor" src="https://img.shields.io/badge/durum-geli%C5%9Ftiriliyor-e0a030?style=for-the-badge&labelColor=0b2438">
</p>

<p align="center">
  <b><a href="../../releases/latest">⬇️ Windows için indir</a></b>
</p>

<p align="center">
  Ücretsiz ve açık kaynak &nbsp;·&nbsp; Windows 10 ve 11 (64 bit) &nbsp;·&nbsp; Reklam yok, takip yok
</p>

<p align="center">
  <a href="README.md">English</a> &nbsp;·&nbsp; <b>Türkçe</b>
</p>

> [!NOTE]
> Bu, PSP emülatörü [PPSSPP](https://github.com/hrydgard/ppsspp)'nin resmi olmayan bir sürümüdür. PPSSPP ekibi, Valve ve Sony ile bağlantısı yoktur. Sorunları onlara değil, [buraya](../../issues) bildirin.

---

## Ne yapıyor?

Birçok PSP oyununda aynı odadaki oyuncular için ad hoc modu var. PPSSPP bunu internete taşıyabiliyor, ama genelde VPN kurmak ya da port açmak gerekiyor. Bu sürüm bağlantıyı Steam üzerinden kuruyor: oyunu kur, arkadaşını davet et, oyna.

- 🌐 **Ayar gerekmez.** VPN, port açma ve sunucu adresi yok. Ağ ayarları senin için yapılır, çıkınca eski hâline döner.
- ✉️ **Steam daveti.** Arkadaşlarını emülatörün içinden davet et ya da oyun kuran arkadaşına listeden katıl.
- 📶 **Gerçek bağlantılar için.** Kaybolan bir paket arkasındakileri bekletmez, diğer oyuncular daha az takılıp ışınlanır.
- 👀 **Kim bağlı, gör.** Her oyuncunun ping'i, paket kaybı ve açtığı oyun görünür. Oyun ya da bölge farklıysa uyarır.
- 🔒 **Sadece arkadaşlar.** Lobiler yalnızca Steam arkadaşlarına açıktır.
- 🔄 **Kendini günceller.** Yeni sürümü bu sayfadan indirir, doğrular ve oyunun ortasında asla yeniden başlamaz.

<p align="center">
  <img src="docs/steam/multiplayer.png" width="100%" alt="Bir oyuncunun bağlı olduğu Steam çok oyunculu penceresi">
</p>

## Nasıl kullanılır?

Oynayacak herkeste bu sürüm, bir Steam hesabı ve aynı oyunun aynı bölge sürümünün kendine ait bir kopyası olmalı.

1. [Sürümler](../../releases/latest) sayfasından `PPSSPP-Steam.zip` dosyasını **indir** ve ayrı bir klasöre çıkar.
2. **Steam'i aç**, giriş yap ve `PPSSPPWindows64.exe`'yi çalıştır.
3. **Kuran:** **Steam ile çok oyunculu > Steam oyunu kur**, sonra **Steam arkadaşlarını davet et**.
4. **Katılan:** Steam'deki daveti kabul et ya da **Steam ile çok oyunculu** ekranında arkadaşının adına bas.
5. Arkadaşının adının yanında **bağlı** yazınca ikiniz de oyunu başlatıp ad hoc ya da kablosuz moduna girin. Orada biri kursun, diğeri katılsın.

> [!TIP]
> Steam oturumunu oyunu açmadan önce kur. Oyun zaten açıksa yeniden başlat.

## Oyunlar

Ad hoc modu olan ve PPSSPP'de çalışan oyunların çalışması beklenir. Şimdiye kadar Steam üzerinden denenenler:

| Oyun | Sonuç |
|---|---|
| Ridge Racer 2 | ✅ Çalışıyor |
| Grand Theft Auto: Vice City Stories | ✅ Çalışıyor |
| OutRun 2006: Coast 2 Coast | 🟡 Çalışıyor. İlk sürümlerden birinde arabalar ara sıra ışınlanıyordu, sonradan yapılan düzeltme henüz denenmedi |

Başka bir oyun denersen [nasıl gittiğini yaz](../../issues). Sony'nin kendi sunucularını kullanan oyunlar (infrastructure modu) Steam üzerinden çalışmaz.

## Sorular

<details>
<summary><b>Steam neden Spacewar oynadığımı gösteriyor?</b></summary>

Spacewar, Valve'ın Steam özelliklerini denemek için sunduğu örnek uygulama. Bu sürüm arkadaşlarına onun üzerinden ulaşıyor. Sürekli görünmesini istemezsen **Ayarlar > Ağ > Açılışta Steam'e bağlan** seçeneğini kapat.

</details>

<details>
<summary><b>Oyun kurunca kolum çalışmıyor</b></summary>

Steam Girdisi kolu almış olabilir. Windows + R'ye `steam://install/480` yaz. Sonra Steam kütüphanende **Spacewar**'a sağ tıkla ve **Özellikler > Kumanda > Steam Girdisini devre dışı bırak** seç.

</details>

<details>
<summary><b>Windows dosya için uyarı veriyor</b></summary>

Program imzalı değil, çünkü imza sertifikası her yıl para istiyor. Güveniyorsan **Ek bilgi > Yine de çalıştır** de.

</details>

<details>
<summary><b>Diğer oyuncular ışınlanıyor</b></summary>

- Steam penceresinde adlarının yanındaki ping ve paket kaybına bak.
- İkiniz de %100 hızda oynamalısınız. Yavaş bilgisayarda işleme çözünürlüğünü düşür.
- Kablo ya da 5 GHz Wi-Fi kullan.

Düzelmezse [sorun bildir](../../issues) ve `memstick/PSP/SYSTEM/steam_log.txt` dosyasını ekle. İçinde son oturumların ölçümleri ve oyuncuların Steam adları var.

</details>

Nasıl çalıştığı, derleme adımları ve emeği geçenler [İngilizce sayfada](README.md#how-it-works).

---

[Anıl](https://github.com/Warhead500metalmonster) tarafından yapay zekâ kodlama asistanlarıyla birlikte yapıldı.

## Yasal

- **Lisans.** PPSSPP gibi [GPL 2.0 ya da sonrası](LICENSE.TXT) ile sunulan özgür yazılımdır, hiçbir garanti verilmez. Yayınlanan sürümlerin kaynak kodu bu depodadır. Steam yardımcısının Steamworks SDK ile birleştirilmesi için [ek izni](Windows/SteamHelper/LICENSE-EXCEPTION.md) vardır. İndirilen paketteki `steam_api64.dll` Valve'ındır ve Valve'ın kendi şartlarına tabidir.
- **Oyunlar.** Oyun dahil değildir, lütfen isteme. Sahip olduğun oyunlardan kendi çıkardığın kopyaları kullan ve yaşadığın yerin yasalarına uy.
- **Markalar.** Resmi olmayan bir sürümdür. PPSSPP ekibi, Sony ve Valve ile bağlantısı yoktur, onlar tarafından desteklenmez. PSP ve PlayStation, Sony Interactive Entertainment'ın; Steam, Valve Corporation'ın markasıdır. Oyun adları sahiplerine aittir.
- **Gizlilik.** Bu sürüm analiz, reklam ya da takip eklemez.
  - **Steam** oturumları taşır. Arkadaşların Steam adını, oyun kurduğunu ve hangi oyunun açık olduğunu görür, Valve'ın gizlilik politikası geçerlidir. Steam ayarlarına göre bağlantı doğrudan kurulabilir, o zaman diğer oyuncuların bilgisayarları IP adresini görebilir.
  - **GitHub**'a yeni sürüm sorulur. Her site gibi IP adresini görür.
  - **Bilgisayarında** `memstick` klasöründeki `steam_log.txt`, oturumların ölçümlerini ve oyuncuların Steam adlarını tutar. Hiçbir yere gönderilmez.
  - PPSSPP'nin kendi internet özellikleri PPSSPP'deki gibi çalışır.
