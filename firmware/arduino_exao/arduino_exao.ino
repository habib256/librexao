// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// LibrExAO — programme d'acquisition pour cartes Arduino (Uno, Nano, Mega,
// Leonardo, Due, MKR, Nano 33, Uno R4…).
//
// La carte mesure ses entrées analogiques à période fixe et envoie une ligne
// de texte par mesure, lisible par LibrExAO comme par le moniteur série :
//
//     # LibrExAO 1 arduino
//     t(s)<TAB>A0(V)<TAB>A1(V)
//     0.0000<TAB>1.2512<TAB>0.0049
//     0.0500<TAB>1.2610<TAB>0.0049
//
// Commandes (une par ligne, envoyées par le logiciel ou tapées à la main) :
//     P 20     période d'échantillonnage en millisecondes (décimales permises)
//     C 3      nombre de voies mesurées : A0 … A(n-1) (Uno 6 au plus, Nano 8,
//              Leonardo et Micro 12, Mega 16)
//     G        départ (t = 0 à cet instant)
//     S        arrêt
//     ?        renvoie la ligne de titres
//
// Une image déjà compilée de ce programme est fournie avec LibrExAO, qui
// l'installe lui-même sur les cartes courantes : l'IDE Arduino ne sert que
// pour modifier le programme.
//
// Adapter le bloc « Réglages » au montage : nombre de voies, tension de
// référence, et au besoin remplacer lireVoie() pour brancher un capteur
// numérique (DS18B20, HC-SR04, BME280…).
#include <Arduino.h>

// ───────────────────────────── Réglages ─────────────────────────────────────
const unsigned long DEBIT = 115200;   // même valeur dans LibrExAO
const uint8_t VOIES_MAX = NUM_ANALOG_INPUTS < 16 ? NUM_ANALOG_INPUTS : 16;   // selon la carte
uint8_t nbVoies = 2;                  // A0 et A1 au démarrage
float periodeMs = 50.0;
const bool DEPART_AUTO = true;        // mesurer dès la mise sous tension

// Tension de référence du convertisseur et nombre de pas.
#if defined(ARDUINO_ARCH_AVR) || defined(ARDUINO_ARCH_MEGAAVR)
const float VREF = 5.0;
const float PAS = 1023.0;
#elif defined(ARDUINO_ARCH_RENESAS_UNO)   // Uno R4 : 5 V
const float VREF = 5.0;
const float PAS = 4095.0;
#define EXAO_12_BITS
#else                                 // cartes 3,3 V : Due, MKR, Nano 33…
const float VREF = 3.3;
const float PAS = 4095.0;
#define EXAO_12_BITS
#endif

// Valeur d'une voie, dans l'unité annoncée par titreVoie().
float lireVoie(uint8_t voie) {
  return analogRead(A0 + voie) * VREF / PAS;
}
void titreVoie(uint8_t voie) {
  Serial.print('A');
  Serial.print(voie);
  Serial.print(F("(V)"));
}
// ─────────────────────────────────────────────────────────────────────────────

const float PERIODE_MIN = 0.2;         // ms
const float PERIODE_MAX = 3600000.0;   // ms (une heure)

bool enCours = false;
// Le temps est compté en microsecondes entières sur 64 bits : sur les cartes
// AVR un « double » n'a que 24 bits de précision, et micros() repasse par zéro
// toutes les 71 minutes.
unsigned long dernierMicros = 0;
uint64_t ecoule = 0;                  // depuis le départ
uint64_t prochaine = 0;               // instant visé pour la prochaine mesure
unsigned long periodeUs = 0;
char ligne[24];
uint8_t longueur = 0;
bool tropLongue = false;

void banniere() { Serial.println(F("# LibrExAO 1 arduino")); }

void titres() {
  Serial.print(F("t(s)"));
  for (uint8_t v = 0; v < nbVoies; v++) {
    Serial.print('\t');
    titreVoie(v);
  }
  Serial.println();
}

// À appeler plus souvent que micros() ne déborde.
void avancerTemps() {
  unsigned long m = micros();
  ecoule += (unsigned long)(m - dernierMicros);   // juste même au passage par zéro
  dernierMicros = m;
}

void reglerPeriode(float ms) {
  if (!(ms >= PERIODE_MIN && ms <= PERIODE_MAX)) return;
  periodeMs = ms;
  periodeUs = (unsigned long)(ms * 1000.0 + 0.5);
  prochaine = ecoule + periodeUs;      // en cours de mesure : effet immédiat
}

void demarrer() {
  titres();
  ecoule = 0;
  prochaine = 0;
  dernierMicros = micros();
  enCours = true;
}

// Secondes avec quatre décimales.
void ecrireTemps(uint64_t us) {
  unsigned long s = us / 1000000UL;
  unsigned int d = (unsigned long)(us - (uint64_t)s * 1000000UL) / 100;
  Serial.print(s);
  Serial.print('.');
  if (d < 1000) Serial.print('0');
  if (d < 100) Serial.print('0');
  if (d < 10) Serial.print('0');
  Serial.print(d);
}

void commande(char* c) {
  switch (c[0]) {
    case 'P': case 'p': reglerPeriode(atof(c + 1)); break;
    case 'C': case 'c': {
      int n = atoi(c + 1);
      if (n >= 1 && n <= VOIES_MAX && n != nbVoies) {
        nbVoies = n;
        if (enCours) titres();         // les colonnes changent
      }
      break;
    }
    case 'G': case 'g': demarrer(); break;
    case 'S': case 's': enCours = false; break;
    case '?': titres(); break;
  }
}

void setup() {
  Serial.begin(DEBIT);
#ifdef EXAO_12_BITS
  analogReadResolution(12);
#endif
  unsigned long debut = millis();
  while (!Serial && millis() - debut < 3000) {}   // cartes à USB natif
  reglerPeriode(periodeMs);
  banniere();
  if (DEPART_AUTO) demarrer();
}

void loop() {
#ifdef __AVR_ATmega32U4__
  // USB natif (Leonardo, Micro) : ouvrir le port ne redémarre pas la carte,
  // contrairement aux autres. On s'annonce donc à chaque connexion.
  static bool branche = Serial.dtr();
  bool dtr = Serial.dtr();
  if (dtr && !branche) {
    delay(10);
    banniere();
    if (DEPART_AUTO) demarrer();
  }
  branche = dtr;
#endif

  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      ligne[longueur] = 0;
      if (longueur && !tropLongue) commande(ligne);
      longueur = 0;
      tropLongue = false;
    } else if (longueur < sizeof(ligne) - 1) {
      ligne[longueur++] = c;
    } else {
      tropLongue = true;               // pas une commande : ligne ignorée
    }
  }
  if (!enCours) return;

  // L'instant visé avance de période en période depuis le départ : les retards
  // ne se cumulent pas.
  avancerTemps();
  if (ecoule < prochaine) return;

  ecrireTemps(ecoule);
  for (uint8_t v = 0; v < nbVoies; v++) {
    Serial.print('\t');
    Serial.print(lireVoie(v), 4);
  }
  Serial.println();
  prochaine += periodeUs;
  // Si la carte ne suit pas la cadence demandée, on saute les mesures manquées.
  avancerTemps();
  if (ecoule > prochaine + periodeUs)
    prochaine += (ecoule - prochaine) / periodeUs * periodeUs;
}
