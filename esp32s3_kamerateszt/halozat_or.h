// Hálózat-őr: mikor kell újracsatlakozni, saját AP-t indítani, vagy újraindítani.
// Tiszta döntési logika (nincs benne Arduino-hívás), PC-n tesztelhető: test/test_halozat_or.cpp
//
// Miért kell: az Arduino-core magától csak bizonyos leválási okoknál csatlakozik újra (pl. AUTH_FAIL = 202
// vagy „inaktivitás miatt leválasztva” = 4 után soha többé), és azt sem veszi észre, ha a WiFi „kapcsolódva”
// van, de semmi nem jut át (pl. az ismétlő újraindult, vagy a címe ütközik). Ezért:
//   - „működik” = van WiFi ÉS mostanában bizonyítottan átjutott forgalom (MQTT-kapcsolat, kiszolgált HTTP-kérés,
//     vagy a router válaszolt) — így a Home Assistant leállása (bróker nem elérhető) NEM hiba;
//   - ha nem működik: 1 perc után kényszerített újracsatlakozás, utána percenként újra;
//   - ha 5 perce nincs WiFi: saját hozzáférési pont is (a háttérben tovább próbálja az ismert hálózatokat);
//     ha az indulás óta még egyszer sem volt WiFi (pl. új helyen), már 30 mp után — így telefonról gyorsan
//     megnézhető, milyen hálózatokat lát;
//   - ha 15 perce nem működik: újraindítás; egymás utáni ilyen újraindításoknál a várakozás duplázódik (max. 16x);
//   - ha valaki a saját AP-ra kapcsolódott (beállít), nem indít újra és nem szakítja meg újracsatlakozással;
//   - időzített újraindítás (pl. 6 óránként), ha be van kapcsolva.
// Minden időt millis()-ben, előjel nélküli kivonással kezel (a 49,7 naponkénti átfordulás nem gond).
#pragma once
#include <stdint.h>

namespace halozat {

enum Teendo : uint8_t { SEMMI = 0, UJRACSATLAKOZAS, AP_BE, AP_KI, UJRAINDITAS_HALOZAT, UJRAINDITAS_IDOZITETT };

struct Beallitas {
  uint32_t ujraUtanMs = 60000;          // ennyi ideje nem működik -> első kényszerített újracsatlakozás
  uint32_t ujraKozMs = 60000;           // ...utána ilyen időközönként
  uint32_t apUtanMs = 5UL * 60000;      // ennyi ideje nincs WiFi -> saját AP is
  uint32_t apElsoMs = 30000;            // ...ha az indulás óta még nem volt WiFi
  uint32_t inditasUtanMs = 15UL * 60000;  // ennyi ideje nem működik -> újraindítás (x 2^visszalepes)
  uint32_t forgalomAblakMs = 180000;    // ennyin belüli forgalom-bizonyíték = működik
  uint32_t idozitettMs = 0;             // időzített újraindítás ennyivel az alapidő után (0 = ki)
  uint8_t visszalepes = 0;              // egymás utáni hálózati újraindítások száma (az előző futásokból)
};

struct Bemenet {
  uint32_t most;          // millis()
  bool wifi;              // WL_CONNECTED (van IP-cím)
  bool vanBizonyitek;     // volt-e már forgalom-bizonyíték
  uint32_t bizonyitek;    // az utolsó bizonyíték ideje (millis)
  uint8_t apKliensek;     // a saját AP-ra kapcsolódott eszközök száma
  uint32_t idozitettAlap; // az időzített újraindítás innen számol (indulás, vagy a beállítás módosítása)
};

struct Allapot {
  bool indult = false;
  bool wifiVolt = false;
  bool voltValaha = false;              // volt-e WiFi az indulás óta
  uint32_t wifiFelSince = 0, wifiLeSince = 0;
  bool rossz = false;
  uint32_t rosszSince = 0, utolsoUjra = 0;
  bool jo = false;
  uint32_t joSince = 0;
  bool apBe = false;
};

inline uint32_t inditasiHatar(const Beallitas &b) {
  uint8_t n = b.visszalepes > 4 ? 4 : b.visszalepes;
  return b.inditasUtanMs << n;  // 15 perc, 30, 60, 120, max. 240 perc
}

// A bizonyíték az aktuális Wi-Fi-csatlakozás után érkezzen.
inline bool frissBizonyitek(const Beallitas &b, const Allapot &a, const Bemenet &in) {
  const uint32_t kor = in.most - in.bizonyitek;
  return in.wifi && in.vanBizonyitek && kor <= b.forgalomAblakMs &&
         kor <= (uint32_t)(in.most - a.wifiFelSince);
}

// Másodpercenként hívandó; egyszerre egy teendőt ad vissza.
inline Teendo lepes(const Beallitas &b, Allapot &a, const Bemenet &in) {
  if (!a.indult) {
    a.indult = true;
    a.wifiVolt = in.wifi;
    a.wifiFelSince = a.wifiLeSince = in.most;
  }
  if (in.wifi && !a.wifiVolt) a.wifiFelSince = in.most;
  if (in.wifi) a.voltValaha = true;
  if (!in.wifi && a.wifiVolt) a.wifiLeSince = in.most;
  a.wifiVolt = in.wifi;

  const bool ok = frissBizonyitek(b, a, in);
  const bool beallit = in.apKliensek > 0;  // valaki a saját AP-n van: ne zavarjuk
  if (ok) {
    a.rossz = false;
    if (!a.jo) { a.jo = true; a.joSince = in.most; }
    if (a.apBe && !beallit) { a.apBe = false; return AP_KI; }
  } else {
    a.jo = false;
    // A türelmi idő csak egy új hibaszakasz kezdetét késlelteti.
    // Az újracsatlakozás önmagában nem törli a már tartó hibát.
    if (!a.rossz) {
      if (in.wifi && (uint32_t)(in.most - a.wifiFelSince) < b.forgalomAblakMs) return SEMMI;
      a.rossz = true;
      a.rosszSince = a.utolsoUjra = in.most;
    }
    const uint32_t rosszIdeje = in.most - a.rosszSince;
    if (rosszIdeje >= inditasiHatar(b) && !beallit) return UJRAINDITAS_HALOZAT;
    const uint32_t apHatar = a.voltValaha ? b.apUtanMs : b.apElsoMs;
    if (!in.wifi && !a.apBe && (uint32_t)(in.most - a.wifiLeSince) >= apHatar) { a.apBe = true; return AP_BE; }
    if (rosszIdeje >= b.ujraUtanMs && (uint32_t)(in.most - a.utolsoUjra) >= b.ujraKozMs && !beallit) {
      a.utolsoUjra = in.most;
      return UJRACSATLAKOZAS;
    }
  }
  if (b.idozitettMs && (uint32_t)(in.most - in.idozitettAlap) >= b.idozitettMs && !beallit) return UJRAINDITAS_IDOZITETT;
  return SEMMI;
}

// Ennyi ideje működik folyamatosan (a visszalépés nullázásához: 10 perc után).
inline uint32_t joIdeje(const Allapot &a, uint32_t most) { return a.jo ? most - a.joSince : 0; }

inline const char *nev(Teendo t) {
  switch (t) {
    case UJRACSATLAKOZAS: return "ujracsatlakozas";
    case AP_BE: return "sajat AP be";
    case AP_KI: return "sajat AP ki";
    case UJRAINDITAS_HALOZAT: return "ujrainditas (halozat)";
    case UJRAINDITAS_IDOZITETT: return "ujrainditas (idozitett)";
    default: return "-";
  }
}

}  // namespace halozat
