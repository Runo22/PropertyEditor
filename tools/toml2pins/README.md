# toml2pins — TOML filtre dosyasından pin listesine

Eski `[[filters]]` biçimindeki TOML dosyasını, `PinnedPropertiesWidget`'ın
okuduğu düz metin pin listesine **bir kerelik** çevirir. Bundan sonra
düzenlenen dosya pin listesidir; TOML bir daha okunmaz.

```
python toml2pins.py filtreler.toml --component "ExtU_ModelA_*_T" -o pins.txt
```

Gereken: Python 3.11 veya üstü (ek paket gerekmez). Daha eski bir Python'da
`pip install tomli` yeterli.

## Neyi neye çevirir

| TOML | Pin listesi |
|---|---|
| `[[filters]]` + `title = "Inputs"` | `[Inputs]` |
| `alan = {}` | `alan` (ad ve seçenek yok) |
| `alias = "Ad"` | ikinci sütun: `alan \| Ad` |
| `range = { min, max, step, precision }` | `min= max= step= precision=` |
| `combobox = [0.0, 1.0]` | `combo=0,1` |
| `"dizi[0]" = { … }` | `dizi[0] \| …` (uygulama `dizi.[0]` olarak okur) |
| `--component` | dosyanın başına bir kez `@ Component` |

Sayılar sade yazılır: `1.0` → `1`, `1e4` → `10000`, `0.0025` olduğu gibi.
Sütunlar her grubun içinde hizalanır.

## Seçenekler

| Seçenek | Ne yapar |
|---|---|
| `--component`, `-c` (zorunlu) | Tüm alanların component'i. `*` ve `?` joker karakterleri kullanılabilir (`ExtU_ModelA_*_T`). Boşluk, `\|` ya da `.` içeremez; scope'lu ad `::` ile yazılır |
| `-o`, `--output` | Yazılacak dosya. Verilmezse çıktı ekrana basılır |
| `--fix-arrays` | Dizi adı yanlış yazılmış elemanları düzeltir (aşağıya bakın) |
| `--strict` | Uyarı varsa çıkış kodu 1 olur (betiklerde kontrol için) |

Uyarılar stderr'e yazılır. Son satır bir özettir:
`toml2pins: 2 groups, 13 lines, 1 warnings`.

Çıkış kodları: `0` tamam, `1` uyarı var (yalnızca `--strict` ile), `2` dosya
okunamadı, TOML bozuk ya da `--component` hatalı.

## Uç durumlar

### Diziler ve yanlış yazılmış adlar

Aynı dizinin elemanları aynı adla yazılmalıdır:

```
enabledFlags
enabledFlags[0] | hinge   | combo=0,1
enabledFlags[1] | brake   | combo=0,1
```

Bir eleman `enabeldFlags[1]` gibi yanlış yazılırsa uygulama onu ayrı bir dizi
sanar ve "not found" der. Betik bunu yakalar: adları birbirine **çok benzeyen**
(%80 ve üzeri) ve **hiç aynı indeksi paylaşmayan** dizi elemanlarını aynı
dizinin yazım hatası sayar.

- Varsayılan: yalnızca uyarır,
  `enabeldFlags, enabledFlag, enabledFlags: one array written differently? Probably enabledFlags`.
- `--fix-arrays` ile düzeltir. Eski ad, satırın üstüne yorum olarak bırakılır
  (`# was: enabeldFlags[1]`).
- Hangi adın doğru olduğuna şöyle karar verilir:
  1. Dizinin tamamı için bir satır varsa (`enabledFlags = {}`), onun adı.
  2. Yoksa en çok kullanılan ad.
  3. Kullanım sayıları eşitse karar verilmez; `--fix-arrays` ile bile yalnızca
     uyarır (`no clear spelling to keep`). Bu durumda TOML'u elle düzeltin.
- Aynı indeksi paylaşan adlar (`flap1[0]` ve `flap2[0]`) **iki ayrı dizi**
  sayılır, adları ne kadar benzerse benzesin.
- Aynı dizide aynı indeks iki kez yazılmışsa uyarır.

### Adlar ve başlıklar

- Adda `|` varsa satırı böleceği için `/` yapılır ve uyarılır.
- Adda ` # ` (iki yanı boşluklu) varsa yorum başlatacağı için `#` yapılır ve
  uyarılır. `Engine #1` gibi bir ad olduğu gibi kalır.
- Ad `k=1` gibi tümü `anahtar=değer` görünümündeyse ve seçenek yoksa,
  uygulama onu seçenek sanmasın diye sona boş bir üçüncü sütun eklenir:
  `alan | k=1 |`.
- `title` yoksa grup `Group 1`, `Group 2`… olarak adlandırılır ve uyarılır.
- Başlıktaki `[` ve `]` işaretleri `(` ve `)` olur, çünkü `[Başlık]` satırını
  bozarlar.
- Alan adında boşluk, `|` ya da `#` varsa uyarır. Satır yine yazılır ama
  uygulama onu hatalı satır olarak gösterir.

### Değerler

- `combobox` içinde sayı olmayan bir değer (`"on"`) atlanır ve uyarılır.
  Aynı değer iki kez yazılmışsa bir kez yazılır. `true`/`false` → `1`/`0`.
- Boş `combobox = []` yazılmaz ve uyarılır.
- `min` > `max` ise satır **olduğu gibi** yazılır ve uyarılır. Uygulama da
  alttaki notta "min is above max" diye gösterir; düzeltmeyi unutmayın.
- `precision` tam sayı ve 0 ya da üstü olmalıdır, değilse atlanır.
- `step` 0 veya eksiyse uyarır.
- Aynı alanda hem `range` hem `combobox` varsa ikisi de yazılır: editör combo
  olur, değer listede yoksa ya da aralık dışındaysa kırmızı görünür.

### Bilinmeyen şeyler

- Bir alanda tanınmayan bir anahtar (ör. `unit = "deg"`) ya da `range` içinde
  tanınmayan bir anahtar varsa atlanır, satırın üstüne yorum olarak bırakılır
  (`# left out: unit = 'deg'`) ve uyarılır.
- Alan değeri tablo değilse (`alan = 3`) düz satır yazılır, eski değer yorum
  olarak kalır.
- `[[filters]]` dışındaki üst düzey tablolar ve `title`/`filter` dışındaki
  anahtarlar atlanır ve uyarılır.
- Hiç `[[filters]]` yoksa ya da bir grubun hiç alanı yoksa uyarır.

### Aynı alan iki grupta

Uygulama bir alanı bir kez gösterir: ilk satırın adı ve limitleriyle. Betik
iki satırı da yazar ama uyarır; hangisini tutacağınıza siz karar verin.

### Dosya kodlaması

`-o` ile yazılan dosya UTF-8'dir; Windows'ta satır sonları CRLF olur (Notepad
ile aynı). Türkçe karakterler sorun çıkarmaz. Ekrana basarken de UTF-8
kullanılır; `>` ile yönlendirmek yerine `-o` kullanmanız önerilir.

## Pin listesinde bilinmesi gerekenler

Çıktı dosyası elle düzenlenmeye devam edecek. Biçimin tamamı
[docs/pinned-properties.md](../../docs/pinned-properties.md#the-pin-list-file)
içinde anlatılıyor. TOML'dan gelenler için önemli noktalar:

- **`@` satırı** bir sonraki `@` satırına kadar geçerlidir; `[Başlık]`
  satırları onu sıfırlamaz. Başka bir component eklemek için araya yeni bir
  `@ BaşkaComponent` satırı yazın. Yalnız `@` yazmak bloğu kapatır.
- `@` altında noktalı bir satır iç içe alandır (`gear.load`). Tek istisna:
  ilk parçası `@` desenine uyan satır (ör. "Copy line for pin list" ile
  yapıştırılan `ExtU_ModelA_V_1_12_T.flap_deg`) kendi component'ini korur.
  Başka bir component'ten yapıştırılan satır alan sanılır ve "not found"
  olur: onu `@` satırının üstüne ya da yalnız `@` satırından sonraya koyun.
- `@ *` altında her satır alan sayılır.
- İki sütunlu satırda ikinci sütun, içindeki her kelime `anahtar=değer` ise
  seçeneklerdir (`alan | min=0`), değilse addır.
- `combo` içinde ondalık virgül yoktur (virgül değerleri ayırır):
  `combo=0.5,1`. Diğer seçeneklerde `min=-0,5` çalışır.
- `combo` sayılarla, `bool` alanlarla (0/1) ve enum'larla (sayısal değeri)
  çalışır; listede olmayan canlı değer kırmızı görünür.

## Testler

```
python -m unittest discover -s tools/toml2pins/test
```

`test/sample.toml` örneğinin beklenen çıktısı `test/sample_expected.txt`
dosyasındadır. C++ tarafındaki `rpe_auto_pin_test` de bu dosyayı uygulamanın
kendi ayrıştırıcısıyla okur, yani dönüştürücü ile uygulama birbirinden
kopamaz. Betiğin çıktısını değiştirirseniz beklenen dosyayı yeniden üretin:

```
python tools/toml2pins/toml2pins.py tools/toml2pins/test/sample.toml -c "ExtU_ModelA_*_T" --fix-arrays -o tools/toml2pins/test/sample_expected.txt
```

## Örnek

Girdi (`filtreler.toml`):

```toml
[[filters]]
title = "Panel Inputs"
[filters.filter]
master_switch = { combobox = [ 0.0, 1.0 ] }
sensor_noise = { range = { min = -1e4, max = 1e4, step = 0.1, precision = 1 } }

[[filters]]
title = "Panel Failures"
[filters.filter]
friction_pct = { alias = "Friction", range = { min = 0.0, max = 1.0, step = 0.1, precision = 1 } }
enabledFlags = {}
"enabledFlags[0]" = { alias = "hinge_enabled", combobox = [ 0.0, 1.0 ] }
"enabeldFlags[1]" = { alias = "brake_enabled", combobox = [ 0.0, 1.0 ] }
```

Komut:

```
python toml2pins.py filtreler.toml -c "ExtU_ModelA_*_T" --fix-arrays -o pins.txt
```

Ekranda:

```
warning: arrays: enabeldFlags, enabledFlags: written as enabledFlags (--fix-arrays)
toml2pins: 2 groups, 6 lines, 1 warnings
```

`pins.txt`:

```
# Pin list made from filtreler.toml by toml2pins.py.
# Edit it freely: the TOML is no longer read.

@ ExtU_ModelA_*_T

[Panel Inputs]
master_switch | combo=0,1
sensor_noise  | min=-10000 max=10000 step=0.1 precision=1

[Panel Failures]
friction_pct    | Friction      | min=0 max=1 step=0.1 precision=1
enabledFlags
enabledFlags[0] | hinge_enabled | combo=0,1
# was: enabeldFlags[1]
enabledFlags[1] | brake_enabled | combo=0,1
```

Sonra uygulamada **⋯ → Choose file…** ile `pins.txt` seçilir (ya da host
`Settings::pinListFile` ile verir).
