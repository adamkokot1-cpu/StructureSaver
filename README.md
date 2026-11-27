# Structure Saver (mod do Geometry Dash, Geode)

Zapisujesz zaznaczoną budowlę razem z jej kolorami i wklejasz ją do innego poziomu.
Kolory BG i Ground (G, G2, MG) **nie są** kopiowane.

## Jak używać
1. W edytorze zaznacz budowlę.
2. Kliknij **Zapisz budowle** u góry ekranu, wpisz nazwę i kliknij **Zapisz**.
3. Otwórz inny poziom, kliknij **Wklej budowle** i wybierz ją z listy.
   Budowla pojawi się na środku ekranu.

Kolory dostają **wolne numery kanałów** w nowym poziomie, więc nie psują
kolorów, które już tam są (np. kanał 5 może się zmienić na 12, ale wygląda tak samo).

## Jak zbudować moda (najprościej: GitHub)
1. Załóż repozytorium na GitHubie i wrzuć do niego wszystkie te pliki
   (razem z folderem `.github`).
2. Wejdź w zakładkę **Actions** – mod zbuduje się sam.
3. Pobierz **Build Output**, w środku jest plik `.geode`.
4. Wrzuć plik `.geode` do folderu `geode/mods` w folderze Geometry Dash.

## Budowanie na komputerze
Zainstaluj Geode SDK i Geode CLI (instrukcja: https://docs.geode-sdk.org),
potem w tym folderze wpisz:
```
geode build
```

## Ograniczenia
- Numery grup (Group ID) zostają takie same, więc mogą się pokryć z grupami w nowym poziomie.
- Triggery kolorów w budowli dalej celują w stare numery kanałów.
- Zapisane budowle leżą w folderze zapisu moda: `geode/mods/.../save/structures`
  (pliki `.json`, możesz je wysyłać znajomym).
