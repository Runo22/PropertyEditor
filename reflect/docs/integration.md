# Projeye adım adım ekleme

PropertyEditor'ü zaten kullanan bir projeye `reflect`'i eklemek için. Her adımın sonunda
proje derlenir ve çalışır. Elle yazılmış kayıtlarla reflect yan yana durur; hepsini bir
günde taşıman gerekmez.

Sonunda elde kalan: tipin bilgisi yalnızca başlıkta, alanın yanında durur. RTTR, flecs ve
editör kaydını derleme sırasında `reflectgen` yazar.

1. [PropertyEditor'ü `reflectgen` dalına al](#1-propertyeditorü-reflectgen-dalına-al)
2. [CMake'te aç](#2-cmakete-aç)
3. [Host'a iki satır ekle](#3-hosta-iki-satır-ekle)
4. [Bir plugin'i tek tiple dene](#4-bir-plugini-tek-tiple-dene)
5. [Plugin'i çıkaran kodu düzelt](#5-plugini-çıkaran-kodu-düzelt)
6. [Kalan tipleri taşı](#6-kalan-tipleri-taşı)
7. [Settings](#7-settings)

[Takılırsan](#takılırsan) · [Sonrası](#sonrası)

Örneklerdeki `external/PropertyEditor`, `host` ve `engine` senin yolların ve hedeflerindir.

## 1. PropertyEditor'ü `reflectgen` dalına al

```bash
git submodule set-branch --branch reflectgen external/PropertyEditor
git submodule update --remote external/PropertyEditor
git add .gitmodules external/PropertyEditor
```

Submodule'ün içinde göndermediğin commit varsa önce onları gönder.

## 2. CMake'te aç

```cmake
set(RPE_WITH_REFLECT ON)                       # yeni satır
add_subdirectory(external/PropertyEditor)
```

CMake'i çalıştır. Windows'ta şunu görmelisin:

```
-- reflect: using C:/Program Files/Microsoft Visual Studio/.../VC/Tools/Llvm/x64/bin/libclang.dll
```

`reflectgen` projenle birlikte derlenir, bu dosyayı da yalnızca başlıkları okumak için
kullanır. Visual Studio'nunki ya da kurulu bir LLVM yoksa CMake onu indirir (30 MB).
İnternetsiz makine: [visual-studio.md](visual-studio.md).

Bu adımda başka hiçbir şey değişmez.

## 3. Host'a iki satır ekle

```cmake
target_link_libraries(host PRIVATE reflect::runtime)
```

```cpp
#include <reflect/Runtime.h>
#include <reflect/Qt.h>

flecs::world world;
reflect::register_std_types(world);            // std::string, std::vector
reflect::register_qt_types(world);             // QString, QColor, QVector, QList
// pluginler bundan sonra yüklenir
```

flecs ve RTTR bir tipi, onu ilk soran modüle bağlar. Bu ortak tipler host'un olmazsa, ilk
soran plugin çıkınca ötekilerin altından kayar.

## 4. Bir plugin'i tek tiple dene

Küçük bir plugin ve içinden bir bileşen seç.

**CMake.** Tek satır; plugin'in `CMakeLists.txt`'inin bulunduğu klasör taranır:

```cmake
target_link_libraries(engine PRIVATE reflect::module)
```

Başlıklar o klasörde değil de ortak bir `include/` altındaysa, bu satırın *yerine* hangileri
olduğunu yaz:

```cmake
reflect_generate(engine HEADERS ../../include/plugins/**/engine*.hpp)
```

**Başlık.** Alanların önüne `PROP(...)`, tiplere `REFLECT(...)`:

```cpp
#include <reflect/Reflect.h>

namespace engine
{
    enum class REFLECT() Phase { Ground, Climb, Cruise };

    struct REFLECT(meta, all) Offset           // bileşenin içinde kullanılan bir yapı
    {
        double x = 0, y = 0;
    };

    struct REFLECT(component) Thrust           // flecs bileşeni
    {
        PROP(label = "Thrust", min = 0, max = 100, slider) double value = 10;
        PROP() Phase phase = Phase::Ground;
        PROP() Offset offset;
        PROP(tooltip = "Anything worth knowing") std::string note;
        double cache = 0;                      // PROP yok: kaydedilmez
    };
}
```

`all`, `PROP` yazmadan bütün public alanları alır.

**Eski kaydı sil:** bu tiplerin `RTTR_REGISTRATION` satırlarını,
`rpe::TypeBridge::registerType<Thrust>()`'ı ve `world.component<Thrust>()`'ı. Silmezsen RTTR
ilk kaydı, yani elle yazılanı tutar; `min`, `label` gibi bilgiler işlemez (log'da uyarı
görürsün).

**Giriş noktaları:**

```cpp
#include <reflect/Runtime.h>

PLUGIN_API void plugin_load(flecs::world* world)
{
    reflect::register_types();                 // RTTR ve editör
    reflect::register_world(*world);           // flecs
    // sistemler, varlıklar: eskisi gibi, bunlardan sonra
}

PLUGIN_API bool plugin_unload(flecs::world* world)
{
    if (!reflect::unregister_world(*world))
        return false;                          // hâlâ kullanılıyor: DLL yüklü kalmalı
    reflect::unregister_types();
    return true;
}
```

İkisi de dünyayı çalıştıran thread'de, iki `progress()` arasında çağrılır.

**Derle ve bak.** CMake `-- reflect: engine: 1 header(s) scanned`, derleme
`reflect engine: src/Thrust.h` yazar. Üretilen kod okunur durumdadır:
`<build>/plugins/engine/reflect_gen/engine/src/Thrust.h.gen.cpp`. Editörde bileşen eskisi
gibi görünür.

## 5. Plugin'i çıkaran kodu düzelt

`plugin_unload` artık cevap veriyor. `false` dönerse DLL'i çıkarma:

```cpp
const auto unload = reinterpret_cast<bool (*)(flecs::world*)>(library->resolve("plugin_unload"));
if (unload(&world))
    library->unload();
// değilse nedeni log'da; plugin yüklü kalır
```

`unregister_world` plugin'in sistemlerini, observer'larını ve bileşenlerini kendisi bulup
kaldırır, elle sildiğin satırlara gerek kalmaz. Varlıklar kalır. Yalnızca `flecs::query`
nesnelerini önce sen yok etmelisin. `false` döndüğü durumlar:

- bir sistemin ya da observer'ın içinden çağrılmıştır,
- başka bir modülün sistemi, sorgusu ya da yapısı plugin'in bir tipini kullanıyordur. Mesaj
  hangisi olduğunu yazar.

Uyarılar rpe'nin log'una `reflect` kategorisiyle düşer; `rpe::setLogHandler` kullanıyorsan
kendi logger'ında görürsün. Ayrıntı: [plugins.md](plugins.md).

## 6. Kalan tipleri taşı

Başlık başlık ilerle. Bir tipi taşıdığında elle yazılmış kaydını aynı anda sil.

| Elle yazdığın | Yerine |
|---|---|
| `class_<T>("ns::T").property("x", &T::x)` | `struct REFLECT(component) T { PROP() double x; };` |
| `metadata(rpe::hint::Min, 0)`, `Max`, `Step`, `Decimals` | `PROP(min = 0, max = 100, step = 5, decimals = 2)` |
| `rpe::hint::Label`, `Tooltip`, `ReadOnly` | `PROP(label = "...", tooltip = "...", readonly)` |
| `rpe::hint::Editor` | `PROP(slider)`, `color`, `file`, `savefile`, `dir`, `text` |
| `rpe::hint::ElementLabel`, `ElementValue` | `REFLECT(element_label = "name", element_value = "value")` |
| kendi anahtarın: `metadata("network", "udp")` | `PROP(meta.network = "udp")` |
| `enumeration<E>("ns::E")(value(...))` | `enum class REFLECT() E` |
| `RPE_REGISTER_FLAGS(E)` | `enum class REFLECT(flags) E` |
| `RPE_REGISTER_OPTIONAL(T)` | gerekmez |
| `TypeBridge::registerType<T>()`, `RPE_REGISTER_COMPONENT(T)`, `bindComponent<T>` | gerekmez, `component` yapar |
| `world.component<T>().member(...)` | gerekmez, `component` ve `meta` yapar |
| `world.component<T>().add(flecs::Sparse)` | `REFLECT(component, add = flecs::Sparse)` |
| `RTTR_REGISTRATION_FRIEND` | `REFLECT_FRIEND` |
| `.method("go", &T::go)` | `FUNC() void go();` |

**Adlar değişmesin.** Pin listesi ve kaydettiğin dosyalar tiplere adlarıyla başvurur. reflect
C++ adını kullanır (`engine::Thrust`). Sen başka bir ad verdiysen onu yaz:
`REFLECT(component, name = "ai::Stats", rttr_name = "Stats")`. İlki flecs'in, ikincisi
RTTR'ın kullandığı addır.

**Bir tipi tek modül kaydeder.** Birden çok plugin'in kullandığı tipler host'un ya da hiç
çıkmayan bir çekirdek DLL'in olur. Host'un kendi klasörü için `reflect::module` yeter; ortak
bir klasörü de alacaksa göster, ve host'ta pluginlerden önce kaydet:

```cmake
reflect_generate(host DIRS . ../shared)
```

```cpp
reflect::register_types();
reflect::register_world(world);
```

**Değiştiremediğin başlıklar** (başka bir aracın ürettikleri) olduğu gibi kalır. Yanına
kendi başlığını koy:

```cpp
#include <reflect/Reflect.h>
#include "ModelA_types.h"

namespace engine
{
    using Pos    REFLECT(meta, all)      = ::Bus_Pos;         // öbürünün içindeki yapı
    using Mode   REFLECT()               = ::Mode_T;          // enum
    using Inputs REFLECT(component, all) = ::ExtU_ModelA_T;
}
```

flecs'teki adı kendi adı kalır (`ExtU_ModelA_T`). Bu yapıların alanlarına tek tek `min` ya da
`label` verilemez.

Bütün anahtarlar: [annotations.md](annotations.md). Kodda `PROP`'un üstünde F12 de listeyi
gösterir.

## 7. Settings

Aynı şey; yalnızca `component` yerine `editable`. flecs'in bundan haberi olmaz:

```cpp
struct REFLECT(editable, meta.group = "Output/Flight Recorder") RecorderSettings
{
    PROP(label = "Address", meta.validator = "ip")       std::string address = "127.0.0.1";
    PROP(label = "Rate", min = 10, max = 100, step = 5)  std::uint8_t rate = 50;
    PROP(label = "Player", file)                         std::string player;
};
```

Plugin tiplerini ve nesnesini dışarı verir:

```cpp
static recorder::RecorderSettings s_settings;

PLUGIN_API void plugin_types(std::vector<rttr::type>* out) { *out = reflect::types(); }
PLUGIN_API void* plugin_settings() { return &s_settings; }
```

Settings penceresi tipleri tanımadan gösterir:

```cpp
std::vector<rttr::type> types;
pluginTypes(&types);
for (const rttr::type& type : types)
    if (const rttr::variant group = reflect::metadata(type, "group"))
    {
        auto* editor = new rpe::VariantEditor;
        editor->setLinked(type, pluginSettings());
        tabs->addTab(editor, QString::fromStdString(group.to_string()));
    }
```

Kendi pencereni kullanacaksan bilgiler `reflect::metadata(property, "label")`, `"min"`,
`"validator"` ile okunur: [settings.md](settings.md). Ayrı bir metadata üreticisine gerek
kalmaz.

## Takılırsan

| Gördüğün | Anlamı ve çözümü |
|---|---|
| CMake: *these headers have REFLECT, but no target generates code for them* | Başlığın sahibi yok. Ait olduğu hedefi `reflect::module`'e bağla ya da `reflect_generate(hedef HEADERS ...)` ile göster. |
| CMake: *X.h is claimed by both a and b* | İki hedef aynı klasörü tarıyor. Her birine kendi `DIRS`'ini ver. |
| CMake: *x is a STATIC_LIBRARY* | Statik kütüphane tip kaydedemez. Onu kullanan exe ya da DLL kaydetsin: `reflect_generate(host DIRS . ../kütüphane)`. |
| Derleme: *unknown PROP key 'lable'; did you mean 'label'?* | Yazım hatası; satırı Error List'te. |
| Derleme: *PROP has no effect: 'X' is not reflected* | Tipin kendisinde `REFLECT(...)` eksik. |
| Derleme: *Cannot open include file: 'reflect/Reflect.h'* | Bu başlığı kullanan başka bir hedef: `target_link_libraries(o_hedef PRIVATE reflect::runtime)`. |
| `reflectgen` başlığın içerdiği bir dosyayı bulamıyor | Hedefin include yollarında o dosya yok ya da başka bir hedef üretiyor: `reflect_generate(... DEPENDS o_hedef)`. |
| Log: *... is already registered with RTTR* | Elle yazılmış kayıt duruyor. O sayılır, açıklamalar sayılmaz; sil. |
| Log: *... is not described to flecs ... register_std_types* | 3. adım eksik ya da plugin'den sonra çağrılıyor. |
| Bileşen editörde yok | `register_types()` ve `register_world()` çağrılıyor mu, tipte `component` var mı? |
| Debug'da flecs: *cannot delete '...' as it is still in use by queries* | Bir `flecs::query` hâlâ duruyor; plugin'i çıkarmadan önce yok et. |
| Class View ya da Ctrl+T tipi yanlış gösteriyor | [visual-studio.md](visual-studio.md#intellisense) içindeki `cpp.hint`. |

## Sonrası

- Başlıkların Qt gibi ağır şeyler içeriyorsa ayrıştırmayı on kat hızlandırır:
  `reflect_set_defaults(PREINCLUDE <QtWidgets/QtWidgets>)`, 2. adımdaki satırların altına.
- Plugin'i değerleri kaybetmeden yeniden yükleme: [plugins.md](plugins.md#hot-reload).
- Kendi kod üreticilerin, kendi anahtarların: [templates.md](templates.md).
- Bütün CMake seçenekleri: [cmake.md](cmake.md).
