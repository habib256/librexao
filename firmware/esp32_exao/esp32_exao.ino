// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// LibrExAO — programme d'acquisition pour ESP32, ESP32-S3 et ESP32-C3 (cœur
// Arduino-ESP32 2.x ou 3.x).
//
// Même format de texte et mêmes commandes que arduino_exao.ino, disponibles
// à la fois sur le câble USB et, si le Wi-Fi est activé, sur une connexion
// TCP (port 3333) : dans LibrExAO, choisir « Réseau (ESP32 Wi-Fi) ».
//
//     # LibrExAO 1 esp32
//     t(s)<TAB>V34(V)<TAB>V35(V)
//     0.0000<TAB>1.2512<TAB>0.0049
//
// Commandes : P <ms> période · C <n> nombre de voies · G départ · S arrêt · ?
//
// Wi-Fi : par défaut la carte crée son propre réseau « LibrExAO-xxxx »
// (adresse 192.168.4.1), ce qui évite toute configuration en salle de TP.
// Pour rejoindre le réseau de l'établissement, renseigner WIFI_SSID.
//
// Une image déjà compilée de ce programme est fournie avec LibrExAO, qui
// l'installe lui-même sur la carte : l'IDE Arduino ne sert que pour modifier
// le programme.
//
// Lignes « # … » : n'y mettre ni virgule, ni point-virgule, ni tabulation, qui
// les feraient prendre pour des titres de colonnes.
#include <Arduino.h>
#include <WiFi.h>
#include <lwip/sockets.h>

// ───────────────────────────── Réglages ─────────────────────────────────────
const unsigned long DEBIT = 115200;
const bool WIFI_ACTIF = true;
const char* WIFI_SSID = "";            // vide : la carte crée son point d'accès
const char* WIFI_MDP = "";
const char* AP_MDP = "";               // vide : point d'accès ouvert (8 caractères min. sinon)
const uint16_t PORT_TCP = 3333;

// Entrées analogiques de l'ADC1, utilisables avec le Wi-Fi actif (l'ADC2,
// GPIO 0, 2, 4, 12-15, 25-27 de l'ESP32, ne l'est pas). Les broches qui
// décident du mode de démarrage sont évitées.
#if CONFIG_IDF_TARGET_ESP32
const uint8_t BROCHES[] = {34, 35, 32, 33, 36, 39};
#elif CONFIG_IDF_TARGET_ESP32S3
const uint8_t BROCHES[] = {1, 2, 4, 5, 6, 7};
#elif CONFIG_IDF_TARGET_ESP32C3
const uint8_t BROCHES[] = {0, 1, 3, 4};
#else
#error "Carte non prévue : indiquer ici ses broches analogiques (ADC1)."
#endif
const uint8_t VOIES_MAX = sizeof(BROCHES);
uint8_t nbVoies = 2;
float periodeMs = 20.0;
const bool DEPART_AUTO = true;

// Valeur d'une voie en volts. analogReadMilliVolts() applique l'étalonnage
// d'usine de la puce ; plage utile environ 0,1 V à 3,1 V (atténuation 11 dB).
float lireVoie(uint8_t voie) {
  return analogReadMilliVolts(BROCHES[voie]) / 1000.0f;
}
// ─────────────────────────────────────────────────────────────────────────────

const float PERIODE_MIN = 0.1;         // ms
const float PERIODE_MAX = 3600000.0;   // ms (une heure)

// Les cartes ESP32-S3 et C3 ont une prise USB reliée à la puce elle-même, une
// prise reliée à un convertisseur USB-série (UART0), ou les deux. Compilé avec
// « USB CDC On Boot », le programme parle sur les deux.
#if ARDUINO_USB_CDC_ON_BOOT
#define LIAISON_UART Serial0
#define LIAISON_USB Serial
#else
#define LIAISON_UART Serial
#endif

WiFiServer serveur(PORT_TCP);
WiFiClient client;
bool enCours = false;
int64_t depart = 0;                    // µs sur 64 bits : pas de débordement
int64_t prochaine = 0;                 // instant visé, compté depuis le départ
int64_t periodeUs = 0;
String tamponUart, tamponUsb, tamponTcp;
bool usbBranche = false;

// Écrit sur le câble et, s'il y a un client, sur le réseau.
void envoyer(const String& texte) {
  bool ailleurs = false;
#ifdef LIAISON_USB
  if (usbBranche) { LIAISON_USB.print(texte); ailleurs = true; }
#endif
  if (client && client.connected()) { client.print(texte); ailleurs = true; }
  // À 115200 bauds l'UART est la liaison la plus lente : quand les mesures
  // partent aussi ailleurs, il saute des lignes entières au lieu de les freiner.
  if (ailleurs && LIAISON_UART.availableForWrite() < (int)texte.length()) return;
  LIAISON_UART.print(texte);
}

String titres() {
  String s = "t(s)";
  for (uint8_t v = 0; v < nbVoies; v++) {
    s += '\t';
    s += 'V';
    s += BROCHES[v];
    s += "(V)";
  }
  s += '\n';
  return s;
}

void reglerPeriode(float ms) {
  if (!(ms >= PERIODE_MIN && ms <= PERIODE_MAX)) return;
  periodeMs = ms;
  periodeUs = (int64_t)(ms * 1000.0 + 0.5);
  prochaine = esp_timer_get_time() - depart + periodeUs;   // en cours de mesure : effet immédiat
}

void demarrer() {
  envoyer(titres());
  depart = esp_timer_get_time();
  prochaine = 0;
  enCours = true;
}

void commande(const String& c) {
  if (c.length() == 0) return;
  switch (c[0]) {
    case 'P': case 'p': reglerPeriode(c.substring(1).toFloat()); break;
    case 'C': case 'c': {
      int n = c.substring(1).toInt();
      if (n >= 1 && n <= VOIES_MAX && n != nbVoies) {
        nbVoies = n;
        if (enCours) envoyer(titres());   // les colonnes changent
      }
      break;
    }
    case 'G': case 'g': demarrer(); break;
    case 'S': case 's': enCours = false; break;
    case '?': envoyer(titres()); break;
  }
}

void lire(Stream& flux, String& tampon) {
  while (flux.available()) {
    char c = flux.read();
    if (c == '\n' || c == '\r') {
      if (tampon.length() <= 32) commande(tampon);   // plus long : pas une commande
      tampon = "";
    } else if (tampon.length() <= 32) {
      tampon += c;
    }
  }
}

// Se présente sur une liaison qui vient de s'ouvrir.
void accueillir(Print& flux) {
  flux.print("# LibrExAO 1 esp32\n");
  flux.print(titres());
}

void demarrerWifi() {
  if (strlen(WIFI_SSID) > 0) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_MDP);
    uint32_t debut = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - debut < 10000) delay(200);
    if (WiFi.status() == WL_CONNECTED)
      envoyer("# Wi-Fi : adresse " + WiFi.localIP().toString() + " port " + String(PORT_TCP) + "\n");
    else
      envoyer("# Wi-Fi : connexion impossible au réseau indiqué\n");
  } else {
    // Lue dans la puce : WiFi.macAddress() ne répond qu'une fois le Wi-Fi démarré.
    uint64_t mac = ESP.getEfuseMac();    // premier octet de l'adresse en poids faible
    char nom[24];
    snprintf(nom, sizeof nom, "LibrExAO-%02X%02X", (unsigned)(mac >> 32) & 0xFF,
             (unsigned)(mac >> 40) & 0xFF);
    WiFi.mode(WIFI_AP);
    if (WiFi.softAP(nom, strlen(AP_MDP) >= 8 ? AP_MDP : nullptr))
      envoyer("# Wi-Fi : réseau " + String(nom) + " adresse " + WiFi.softAPIP().toString() +
              " port " + String(PORT_TCP) + "\n");
    else
      envoyer("# Wi-Fi : impossible de créer le réseau\n");
  }
  serveur.begin();
  serveur.setNoDelay(true);
}

// Un ordinateur mis en veille ou hors de portée ne ferme pas la connexion :
// sans cette surveillance, il interdirait la place au suivant.
void surveiller(WiFiClient& c) {
  int oui = 1, repos = 5, intervalle = 3, essais = 3;   // secondes
  c.setSocketOption(SOL_SOCKET, SO_KEEPALIVE, &oui, sizeof oui);
  c.setSocketOption(IPPROTO_TCP, TCP_KEEPIDLE, &repos, sizeof repos);
  c.setSocketOption(IPPROTO_TCP, TCP_KEEPINTVL, &intervalle, sizeof intervalle);
  c.setSocketOption(IPPROTO_TCP, TCP_KEEPCNT, &essais, sizeof essais);
}

void setup() {
  LIAISON_UART.setTxBufferSize(1024);
  LIAISON_UART.begin(DEBIT);
#ifdef LIAISON_USB
  LIAISON_USB.begin(DEBIT);
#endif
  analogReadResolution(12);
  for (uint8_t v = 0; v < VOIES_MAX; v++) analogSetPinAttenuation(BROCHES[v], ADC_11db);
  delay(300);
  envoyer("# LibrExAO 1 esp32\n");
  reglerPeriode(periodeMs);
  if (WIFI_ACTIF) demarrerWifi();
  if (DEPART_AUTO) demarrer();
}

void loop() {
  if (WIFI_ACTIF) {
    if (!client || !client.connected()) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
      WiFiClient nouveau = serveur.accept();
#else
      WiFiClient nouveau = serveur.available();
#endif
      if (nouveau) {
        client = nouveau;
        client.setNoDelay(true);
        surveiller(client);
        tamponTcp = "";
        accueillir(client);
      }
    } else {
      lire(client, tamponTcp);
    }
  }
#ifdef LIAISON_USB
  // Ouvrir la prise USB de la puce ne la redémarre pas toujours.
  bool branche = (bool)LIAISON_USB;
  if (branche && !usbBranche) accueillir(LIAISON_USB);
  usbBranche = branche;
  lire(LIAISON_USB, tamponUsb);
#endif
  lire(LIAISON_UART, tamponUart);
  if (!enCours) return;

  // L'instant visé avance de période en période depuis le départ : les retards
  // ne se cumulent pas.
  int64_t ecoule = esp_timer_get_time() - depart;
  if (ecoule < prochaine) return;

  String l = String(ecoule / 1e6, 4);
  for (uint8_t v = 0; v < nbVoies; v++) {
    l += '\t';
    l += String(lireVoie(v), 4);
  }
  l += '\n';
  envoyer(l);
  prochaine += periodeUs;
  // Cadence impossible à tenir : on saute les mesures manquées.
  ecoule = esp_timer_get_time() - depart;
  if (ecoule > prochaine + periodeUs)
    prochaine += (ecoule - prochaine) / periodeUs * periodeUs;
}
