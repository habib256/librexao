# LibrExAO

Acquisition de mesures (ExAO) et traitement de données expérimentales, pour la
physique-chimie au collège, au lycée et dans le supérieur. Logiciel libre sous
licence **GNU GPL version 3 ou ultérieure**.

**Essayer sans rien installer :** <https://habib256.github.io/librexao/>
(version navigateur ; le port série demande Chrome, Edge ou Chromium).

LibrExAO reprend la manière de travailler des tableurs-grapheurs scientifiques
utilisés en classe : un tableau de grandeurs, des grandeurs calculées écrites
comme au tableau (`v=diff(x,t)_m/s`), un graphe, une modélisation avec
incertitudes. C'est une écriture originale : aucun code d'un autre logiciel
n'est repris.

Un seul programme, en C++17, pour Windows, macOS, Linux (Raspberry Pi compris)
et le navigateur (WebAssembly) — donc aussi les Chromebooks.

## Ce que fait le logiciel

| Domaine | Fonctions |
|---|---|
| Grandeurs | variables expérimentales, paramètres (une valeur par page), grandeurs calculées ; plusieurs pages (séries de mesures) par document ; unités ; tri, suppression de lignes |
| Expressions | `+ - * / ^`, fonctions usuelles, `if(test,a,b)`, dérivée `diff(y,x)`, primitive `intg(y,x)`, lissage, statistiques de colonne, indexation `x[i-1]`, méthode d'Euler (`v[0]=…`, `v[i]=v[i-1]+…`), degrés ou radians |
| Incertitudes | incertitude-type saisie par grandeur (`0.02`, `0.01*U`…), propagation aux grandeurs calculées, barres d'incertitude |
| Graphe | plusieurs courbes, axe de droite, échelles logarithmiques, superposition des pages, deux curseurs (écarts, pente, 1/Δ) |
| Modélisation | modèles prédéfinis ou libres `y(x)=a*x+b`, équations différentielles `y'=…` et `y''=…`, paramètres fixés, intervalle de confiance à 95 % (Student), écart relatif, χ² réduit avec incertitudes sur x et y, résidus |
| Fourier | spectre d'amplitude, fenêtres (rectangulaire, Hann, Hamming, Blackman, sommet plat), table des pics |
| Statistique | histogramme, moyenne, écart-type, incertitude de type A, intervalle à 95 % ; sur une colonne ou sur un paramètre d'une page à l'autre |
| Acquisition | temporelle ou point par point, tracé en direct ; port série, Wi-Fi (TCP), capteurs Vernier Go Direct en USB, simulateur intégré ; installation du programme de mesure sur les cartes Arduino et ESP32 |
| Fichiers | format natif `.exao` (texte) ; lecture et écriture `.rw3` ; import et export CSV / texte tabulé |

## Matériel

| Matériel | Prise en charge |
|---|---|
| **Arduino Uno, Nano** (ancien et nouveau chargeur), **Mega 2560, Leonardo, Micro** | Directe, par USB. LibrExAO installe lui-même son programme de mesure sur la carte (bouton « Préparer la carte… ») : ni IDE Arduino, ni avrdude. |
| **ESP32, ESP32-S3, ESP32-C3** (modules de 4 Mo ou plus) | Directe, par USB ou par Wi-Fi (port TCP 3333). Même installation intégrée, sans esptool. |
| **Autres cartes Arduino** (Due, MKR, Nano 33, Nano Every, Uno R4…) | Directe par le port série, mais le programme doit être installé avec les outils de la carte : `firmware/arduino_exao`, ou n'importe quel programme qui écrit ses mesures en texte. |
| **micro:bit, Raspberry Pi Pico, STM32…** | Directe, dès lors que la carte écrit du texte sur son port série. |
| **Instruments à sortie série** (balances, multimètres, pH-mètres avec RS-232 ou USB-série) | Directe si l'instrument envoie des nombres en texte ; le journal du panneau Acquisition montre ce qui arrive. |
| **Capteurs analogiques Vernier (BTA) ou autres sur carte Arduino** | Par la carte : la tension est mesurée, l'étalonnage s'écrit dans les expressions (`F=4.9*U-12.25_N`). |
| **Capteurs Vernier Go Direct** | Directe, par le câble USB, sans logiciel Vernier (version installée seulement). Pas de Bluetooth. Écrit d'après les bibliothèques publiées par Vernier ; **jamais essayé sur un vrai capteur**. |
| **Vernier LabQuest, Go!Link ; PASCO** | Pas d'acquisition directe. Import des fichiers CSV exportés par Graphical Analysis, Logger Pro, SPARKvue ou Capstone. |
| **Centrales françaises** (Eurosmart Sysam, Jeulin, Pierron, Sordalab, Orphy/Micrelec) | Pas d'acquisition directe : leurs protocoles ne sont pas publics. Import des fichiers `.rw3`, CSV et texte produits par leurs logiciels (LatisPro, Atelier scientifique…). |

### Préparer une carte neuve

1. Brancher la carte, ouvrir l'onglet Acquisition, source « Port série ».
2. Cliquer sur « Préparer la carte… ». Le modèle est reconnu pour les cartes
   Arduino d'origine ; sinon (circuits CH340, CP2102, FTDI, ESP32) le choisir
   dans la liste. La puce est vérifiée avant toute écriture.
3. « Installer le programme », puis Démarrer. Le programme qui était sur la
   carte est effacé.

Entrées mesurées : A0 et A1 sur Arduino ; GPIO 34 et 35 sur ESP32, 1 et 2 sur
ESP32-S3, 0 et 1 sur ESP32-C3. Pour plus de voies, envoyer par exemple `C 4`
depuis le Journal du panneau Acquisition.

Une carte ESP32 ainsi préparée crée un réseau Wi-Fi **ouvert, sans mot de
passe**, `LibrExAO-xxxx` : toute personne à portée peut s'y connecter. Pour le
changer, il faut modifier les réglages en tête de `firmware/esp32_exao` et
recompiler.

L'installation n'est pas possible depuis le navigateur, qui lit en revanche une
carte déjà préparée.

**Linux** : l'accès aux ports série et aux capteurs USB demande une
autorisation, à donner une fois :

```bash
sudo cp packaging/linux/70-librexao.rules /etc/udev/rules.d/
sudo udevadm control --reload         # puis rebrancher l'appareil
```

### Format attendu sur le port série

Une ligne par mesure ; valeurs séparées par une tabulation, un point-virgule,
une virgule ou un espace ; point ou virgule décimale.

```
t(s);U(V);I(mA)        ← ligne de titres facultative : noms et unités
0.00;1.52;0.31
0.05;1.61;0.29
```

Sont aussi compris : une valeur seule par ligne (`Serial.println(x)`), et les
paires `nom:valeur` du traceur série Arduino (`Temp:23.5,Hum:45`). Si la
première colonne s'appelle `t`, `temps`, `ms`, `millis`… elle sert de temps ;
sinon l'ordinateur date chaque mesure à sa réception.

## Construire

```bash
./setup_deps.sh                       # une fois : outils, et sources épinglées (Dear ImGui, ImPlot, hidapi, GLFW)
cmake -S . -B build
cmake --build build --parallel        # → build/librexao
ctest --test-dir build                # tests du cœur de calcul et de l'acquisition
./build/librexao --exemple
```

hidapi (accès aux capteurs USB) est compilé dans le programme ; GLFW aussi, sous
macOS et Windows. Le programme obtenu ne demande donc rien d'autre à
l'utilisateur. Les programmes des cartes, déjà compilés, sont dans
`firmware/prebuilt` et y sont inclus à la construction :
`firmware/build_firmware.sh` (avec arduino-cli) ne sert qu'à les régénérer après
une modification.

Version navigateur (nécessite Emscripten) :

```bash
./build_wasm.sh --serve               # → web/dist/, servi sur http://localhost:8080
```

Le port série dans le navigateur passe par Web Serial : Chrome, Edge ou
Chromium, sur une page en `https` ou `localhost`. La connexion Wi-Fi directe
(TCP) n'existe que dans la version installée.

Options CMake : `-DEXAO_GLES=ON` (OpenGL ES 3.0, pour Raspberry Pi),
`-DEXAO_BUILD_APP=OFF` (cœur et tests seulement), `-DEXAO_HID=OFF` (sans les
capteurs Vernier), `-DEXAO_EMBED_FIRMWARE=OFF` (sans les programmes des cartes,
environ 2,9 Mo), `-DEXAO_BUNDLED_GLFW=OFF` (GLFW du système), `-DEXAO_WERROR=ON`.

## Organisation du code

```
src/core/   calcul, modèle de données, fichiers — sans interface ni code système
src/acq/    analyse des lignes reçues, session d'acquisition, transports (série, TCP, Web Serial),
            programmation des cartes (Flash*.cpp), capteurs Go Direct (GoDirect, Hid)
src/ui/     application Dear ImGui + ImPlot sur GLFW/OpenGL ; un panneau par fichier
firmware/   programmes pour Arduino et ESP32 ; prebuilt/ : images compilées
cmake/      inclusion de ces images dans le programme
packaging/  règle udev pour Linux
tests/      tests unitaires (ctest)
```

## État de cette version (0.1)

**Essayé sur du vrai matériel : une carte Arduino Uno seulement** (macOS).
LibrExAO l'a reconnue par ses identifiants USB, y a installé son programme de
mesure par son propre téléverseur (2,7 s, relecture vérifiée), puis a fait une
acquisition de 3 s à 20 ms réglée depuis le logiciel : 151 points, pas de
0,0200 s. L'essai a été fait par les mêmes fonctions que le bouton « Préparer la
carte », appelées depuis un programme d'essai ; le bouton lui-même n'a pas été
cliqué avec une carte. Aucune autre carte et aucun capteur Vernier n'ont été
essayés. Ce qui a été exécuté par ailleurs :

- macOS (Apple Silicon) : compilation, tests, interface, acquisition sur le
  simulateur intégré.
- Programmation des cartes Arduino : essayée contre les vrais chargeurs de
  démarrage d'Arduino exécutés dans un simulateur de processeur (simavr), pour
  Uno, Nano, Mega 2560, Leonardo et Micro. Le programme installé y démarre.
- Programmation des ESP32, S3 et C3 : essayée contre le vrai code en mémoire
  morte d'Espressif, dans l'émulateur QEMU ; le contenu écrit est identique à
  l'image. Le programme de mesure lui-même n'a pas pu y être observé en
  fonctionnement (l'émulateur n'a pas de radio Wi-Fi ; les images ESP32 et S3
  n'y affichent rien). Deux cas n'ont été essayés que contre un chargeur simulé
  par les tests : les ESP32 dont la mémoire flash est dans la puce (PICO-D4,
  U4WDH) et l'ESP32-C3 de révision 1.1 ou plus relié par son port USB natif.
- Capteurs Go Direct : essayés seulement contre un appareil simulé, écrit
  d'après les mêmes sources que le programme, y compris le débranchement en
  cours de mesure et le refus d'une commande par le capteur.
- Windows : le programme se compile (MinGW-w64, depuis macOS) mais n'a jamais
  été lancé. Version navigateur : publiée sur GitHub Pages et
  affichée dans Chrome ; ni une acquisition ni le port série n'y ont été essayés.
- Linux (Ubuntu, intégration continue de GitHub) : compilation et tests réussis ;
  l'interface n'y a pas été lancée et aucune carte n'y a été branchée.

**Non essayés** : la remise à zéro par les lignes DTR/RTS et les adaptateurs
USB-série réels ailleurs que sur l'Arduino Uno, le débranchement d'une carte en cours de mesure
(simulé seulement, sur un pseudo-terminal de macOS), le Wi-Fi, l'exactitude des entrées
analogiques (lues sur l'Uno, mais sans tension connue) ; l'interface et le matériel sous Linux ;
le compilateur MSVC ; les fichiers réels exportés par les logiciels Vernier, PASCO
ou français ; la lecture de fichiers `.rw3` comportant plusieurs pages ou des
paramètres (le format n'est pas publié ; le lecteur suit la structure observée
dans des fichiers réels, et l'écriture `.rw3` n'a pas été relue par le logiciel
d'origine).

Ne sont pas faits : nombres complexes, filtres et corrélation, pointage vidéo,
acquisition sonore, impression.

## Licences

LibrExAO : Copyright (C) 2026 VERHILLE Arnaud — licence GNU GPL version 3 ou
ultérieure (GPL-3.0-or-later, fichier `LICENSE`). Dear ImGui et ImPlot : MIT.
GLFW : zlib. hidapi : GPL-3.0 (l'une des licences proposées). Police Droid
Sans : Apache 2.0.

Les images de `firmware/prebuilt` contiennent, outre les programmes de
LibrExAO, du code de tiers sous leurs propres licences : cœur Arduino AVR, cœur
Arduino-ESP32, ESP-IDF et bibliothèques Wi-Fi précompilées d'Espressif. La
compatibilité de ces dernières avec la GPL n'a pas été examinée.
