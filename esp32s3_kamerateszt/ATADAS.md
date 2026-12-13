# Átadás: ESP32-S3 kamerateszt (v19)

Állapot: 2026-12-13. A program **lefordul, de az eszközre még nincs feltöltve**,
tehát a v19 élesben nincs kipróbálva.

## Mi ez
Kamerateszt Freenove ESP32-S3 WROOM CAM lapra. JPEG képet készít időzítve, és weben adja ki.
Közben pingeli a routert, és méri, hogy a kamera mintavételi időköze befolyásolja-e a Wi-Fi-t.

- Mintavétel: 1 s (gyors) vagy 10 s (lassú). VGA, ha van PSRAM, különben QVGA.
- Weboldalak:
  - `/` élőkép
  - `/kep` a legutóbbi kép
  - `/ping` életjel
  - `/config` Wi-Fi-beállítás, `admin` felhasználóval
- Jelszó: induláskor véletlen 16 karakteres jelszót készít, és NVS-be menti. Ez az admin oldal, a beállító AP
  és a hálózati feltöltés (OTA) jelszava. A soros porton csak AP módban írja ki.
- Beállító AP: `ESP32-CAM-teszt`, a fenti jelszóval → http://192.168.4.1/config
- Hálózati feltöltés: Arduino IDE → Port → `esp32-cam`.

## Fordítás
```
arduino-cli compile -b esp32:esp32:esp32s3:PSRAM=opi,FlashSize=8M,PartitionScheme=default_8MB esp32s3_kamerateszt
```
Ezzel fordult hiba és figyelmeztetés nélkül (esp32 core 3.3.11). A PSRAM- és a flash-beállítást nem a projektből
vettem: ellenőrizd, hogy egyezik-e a lappal.

## Soros parancsok (115200 baud)
- `1` / `0`: 1 s-os vagy 10 s-os mintavétel (méréssorozat közben nem működik)
- `a`: méréssorozat indítása. 6 futás, felváltva 1 s és 10 s, mindegyik újraindítás után. Egy futás addig tart,
  amíg 5 egymást követő ping 30 ms alatt nem marad, legfeljebb 240 s-ig. Az eredményt NVS-be menti (`ping-test`).
- `x`: a méréssorozat leállítása
- `r`: az eredmények kiírása

## Új a v19-ben: hálózat-őr
A döntési logika a nyomásmérő hálózat-őréből indult. A kamerás változat regressziós tesztje a repóban található (`tests/halozat_or_test.cpp`).

- **Működik** = van Wi-Fi, és az aktuális csatlakozás óta érkezett pingválasz, amely legfeljebb 3 perces.
- A kezdeti türelmi idő a már futó hibaszámlálót nem nullázza. Az átjáró változásakor a ping az új címre indul.
- Ha nem működik:
  - 1 perc után újracsatlakozik, utána percenként újra;
  - 5 perc Wi-Fi nélkül elindítja a beállító AP-t;
  - 15 perc után újraindul. Egymás utáni újraindításoknál a várakozás duplázódik, legfeljebb 240 percig.
    A számláló túléli a szoftveres újraindítást.
- Ha induláskor nem jön fel a router, a beállító AP elindul, de a program a háttérben tovább próbálja a routert.
  A beállító AP-t akkor állítja le, ha az aktuális csatlakozás óta sikeres ping érkezett és senki sem használja az AP-t. Ez a v19 előtt nem így volt: az AP kézi újraindításig fennmaradt.
- Nem lép közbe, ha:
  - valaki a beállító AP-ra kapcsolódott;
  - méréssorozat fut;
  - `directWifi = true`;
  - nincs mentett hálózat;
  - `networkWatchdog = false`.
- Napló: `[NET] action=... wifi=... proof_age_s=... backoff=... reconnects=...`

## Teendő: kipróbálás az eszközön
1. Feltöltés után kapcsold ki a routert, indítsd újra az ESP-t, és várd meg, hogy az AP elinduljon.
2. Kapcsold be a routert. Kb. 2 percen belül a `[NET] action=ujracsatlakozas`, majd a `[NET] action=sajat AP ki`
   sornak kell megjelennie.
3. Nincs kipróbálva a „csatlakozva van, de nem jut át semmi” eset. Itt a program bontás után azonnal újracsatlakozik;
   a nyomásmérő ilyenkor előbb hálózatot keres. Ha ez nem működik megbízhatóan, ezt érdemes ott megnézni.

## Ismert, nem javított
- 10 s-os mintavételnél a `/kep` az idő nagy részében 503-at ad, mert 1,5 s-nál (`maxFrameAgeMs`) régebbi képet nem
  küld. A weboldal ilyenkor hibát ír ki. Ha ez nem szándékos diagnosztika, a korlátot a mintavételi időközhöz kell
  igazítani.
- A kézi `0`/`1` mérésnél a hálózat-őr be van kapcsolva. A 3 perces újracsatlakozás elfedheti a vizsgált jelenséget;
  ilyenkor `networkWatchdog = false`.
- Nincs átnézve: `esp32s3_kamera_ping_ab`, `esp32s3_router_ping`.
