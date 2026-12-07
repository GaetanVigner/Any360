# Jouer à un titre Any360 en streaming depuis un NAS TrueNAS SCALE

Ce guide déploie un conteneur qui fait tourner la **version Linux** d'un jeu porté avec Any360 sur un NAS
**TrueNAS SCALE 25.04 ou plus récent**, sans écran, et qui la diffuse vers **Moonlight** (PC, TV, téléphone) grâce à
**Sunshine**. L'exemple est Crackdown sur un mini-PC Intel N100 dont le pool s'appelle `Main`. Pour un autre jeu, on
remplace seulement les dossiers et les variables `TITLE_*`.

TrueNAS lui-même n'est pas modifié : tout passe par Portainer et par des datasets. Les seules options qui touchent au
système sont facultatives et marquées comme telles (limite de l'ARC ZFS, chargement de `uinput`).

> **Statut :** l'image, l'entrypoint, Sunshine et le démarrage du jeu (fenêtre, Vulkan, son) ont été vérifiés sur PC,
> sans GPU (rendu logiciel llvmpipe, sur lequel le moteur de rendu d'Any360 refuse de démarrer). La version Linux n'a
> encore jamais tourné sur un vrai GPU Intel, et aucun client Moonlight ni aucune manette n'a été essayé. Le premier
> lancement sur le N100 est donc le vrai test : gardez la section [Dépannage](#9-dépannage) sous la main.
>
> Performances attendues sur un N100 (UHD Graphics 24 EU), à titre d'estimation et non de mesure : environ 25 à 35 images
> par seconde en 720p, limitées par le GPU.

## Sommaire

1. [Ce qu'il faut](#1-ce-quil-faut)
2. [Vérifier le GPU et /dev/uinput sur le NAS](#2-vérifier-le-gpu-et-devuinput-sur-le-nas)
3. [Créer les datasets](#3-créer-les-datasets)
4. [Produire la version Linux du jeu et la copier](#4-produire-la-version-linux-du-jeu-et-la-copier)
5. [Construire l'image](#5-construire-limage)
6. [Mémoire : faire de la place (facultatif)](#6-mémoire--faire-de-la-place-facultatif)
7. [Déployer la stack dans Portainer](#7-déployer-la-stack-dans-portainer)
8. [Appairer Moonlight et jouer](#8-appairer-moonlight-et-jouer)
9. [Dépannage](#9-dépannage)
10. [Arrêter ou tout supprimer proprement](#10-arrêter-ou-tout-supprimer-proprement)

## 1. Ce qu'il faut

- TrueNAS SCALE 25.04 ou plus récent, avec l'app **Portainer** installée.
- Un GPU dans le NAS (ici l'iGPU Intel du N100), visible dans `/dev/dri`.
- Environ **4 Gio de RAM libre** pour le jeu (estimation, pas encore mesurée en jeu). Le conteneur est limité à 4 Gio.
- Environ 7 Gio de disque : les fichiers du jeu (Crackdown : 6,2 Go), la version Linux (150 Mo), les caches.
- Votre propre copie du jeu : l'ISO Xbox 360 extraite. Le dossier `game/assets` d'un portage contient exactement ces
  fichiers.
- Un PC Windows avec WSL pour compiler la version Linux (étape 4).
- Un client Moonlight et une manette.

## 2. Vérifier le GPU et /dev/uinput sur le NAS

Dans l'interface TrueNAS : **System > Shell** (ou en SSH). Ces commandes ne font que lire.

```sh
ls -l /dev/dri
```

Vous devez voir `card0` (ou `card1`) et **`renderD128`**. Si l'app Jellyfin utilise déjà l'accélération matérielle, c'est
bon signe : le pilote i915 est chargé. Plusieurs conteneurs peuvent partager `/dev/dri` sans problème.

Notez les numéros de groupe (GID) qui possèdent ces périphériques :

```sh
getent group video render input
ls -ln /dev/dri
```

Exemple de sortie : `video:x:44:`, `render:x:107:`, `input:x:105:`. Reportez ces trois nombres dans la section
`group_add` du compose (étape 7). Le conteneur tourne en root, donc ces groupes ne sont pas strictement nécessaires. Ils
servent si vous passez un jour le conteneur en utilisateur non root, et ils ne coûtent rien.

Vérifiez ensuite `/dev/uinput`, par lequel Sunshine crée les manettes virtuelles :

```sh
ls -l /dev/uinput
```

S'il n'existe pas, le module n'est pas chargé. Il faut alors ajouter une seule commande au démarrage du NAS (seule
modification système nécessaire, et seulement dans ce cas) : **System > Advanced Settings > Init/Shutdown Scripts > Add**,
Type *Command*, Command `modprobe uinput`, When *Post Init*. Puis lancez `modprobe uinput` une fois à la main.

Vérifiez enfin que les ports de Sunshine sont libres (le conteneur utilise le réseau de l'hôte) :

```sh
ss -tulpn | grep -E ':(4798[4-9]|4799[0-9]|4800[0-9]|48010)\b' || echo "ports libres"
```

## 3. Créer les datasets

**Datasets > Main > Add Dataset**, preset *Generic*. Créez cette arborescence :

| Dataset | Monté dans le conteneur | Contenu |
|---|---|---|
| `Main/any360` | | Parent |
| `Main/any360/titles/crackdown` | `/title` | La version Linux du jeu (exécutable et bibliothèques). Les logs du jeu s'y écrivent aussi. |
| `Main/any360/games/crackdown` | `/game` (lecture seule) | Les fichiers du jeu (l'ISO extraite) |
| `Main/any360/data/crackdown` | `/data` | Sauvegardes, réglages, cache de pipelines du jeu |
| `Main/any360/sunshine` | `/config` | Configuration de Sunshine, appairages |
| `Main/any360/cache` | `/cache` | Cache de shaders de Mesa |

**Important pour `games/crackdown` :** à la création, ouvrez **Advanced Options** et réglez **Case Sensitivity** sur
**Insensitive**. Ce réglage ne peut plus changer ensuite. Les jeux Xbox 360 demandent leurs fichiers sans respecter la
casse du disque : Crackdown cherche `default.xex` alors que le fichier s'appelle `Default.xex`. Sur un dataset sensible
à la casse (le défaut), le jeu s'arrête aussitôt avec `Entrypoint XEX not found`. Vérifié sur un système de fichiers
Linux sensible à la casse.

Les autres datasets peuvent garder les réglages par défaut, et `titles` peut être un simple dossier. Le conteneur tourne
en root, il n'y a donc aucune permission ACL à régler.

Pour copier des fichiers depuis Windows, le plus simple est un partage SMB temporaire sur `Main/any360` (**Shares >
Windows (SMB) Shares > Add**). Sinon, `scp` ou WinSCP en SSH.

### Les fichiers du jeu

Copiez le contenu de l'ISO extraite (le dossier qui contient `default.xex`, `Audio`, `Streaming`...) dans
`Main/any360/games/crackdown`. Sur le PC, c'est le dossier `game\assets` du portage.

```sh
ls /mnt/Main/any360/games/crackdown/ | grep -i default.xex
```

## 4. Produire la version Linux du jeu et la copier

La version Linux se compile dans WSL (Ubuntu 20.04), à partir du dépôt du portage. Pour Crackdown, la procédure
complète est dans `docs/linux.md` du dépôt du portage (`F:\Crackdown\crackdown-any360-sys`). En résumé :

1. Préparez une fois l'environnement de build Ubuntu 20.04 avec `tools/setup-linux-build-env.sh` (clang 20, runtime
   GCC 13, CMake). La commande `wsl --import ...` est donnée dans `docs/linux.md`.
2. Sous Windows, `tools/codegen.ps1` doit avoir généré `generated/default`.
3. Le build utilise toujours la **dernière version d'Any360**, au minimum **v0.1.576** (592aa81). Mettez d'abord le
   dépôt Any360 utilisé par le build (`CRACKDOWN_ANY360_DIR`, par défaut `../any360`) à jour sur `origin/main`, puis
   notez sa version :

   ```sh
   git -C ../any360 fetch origin && git -C ../any360 checkout origin/main
   python3 -I ../any360/tools/any360_version.py --long
   ```

   Le calcul de la version a besoin de l'historique git : le dépôt Any360 doit être un vrai clone, pas une copie de
   fichiers.
4. Dans WSL, depuis le dépôt :

   ```sh
   tools/build.sh release
   ```

   Le résultat est dans `out/build/linux-amd64-release/`.

   Autre possibilité : `tools/package-linux.sh` produit l'AppImage
   `dist/CrackdownRecompiled-v…-x86_64.AppImage`. On l'extrait avec `./CrackdownRecompiled-…AppImage --appimage-extract`,
   et le dossier `squashfs-root/usr/bin/` contient les mêmes fichiers que ci-dessous.
5. Copiez dans `Main/any360/titles/crackdown` **uniquement** ces fichiers du dossier de build :

   ```
   crackdown              (l'exécutable)
   librexruntime.so
   librexgpu-xenos.so
   crackdown.toml
   assets/                (tout le dossier)
   glyphs/                (tout le dossier)
   ```

   Par exemple depuis WSL, une fois le partage SMB monté sur `Z:` :

   ```sh
   cd out/build/linux-amd64-release
   cp -r crackdown librexruntime.so librexgpu-xenos.so crackdown.toml assets glyphs /mnt/z/titles/crackdown/
   ```

   `runtime-lib/` est inutile : l'image a un `libstdc++` plus récent. Le reste (`CMakeFiles`, `lto-cache`, `*.ninja`...)
   ne sert qu'au build.
6. Sur le NAS, rendez l'exécutable exécutable (une copie SMB perd ce droit, et le conteneur le remet de lui-même s'il
   le peut) :

   ```sh
   chmod +x /mnt/Main/any360/titles/crackdown/crackdown
   ```

À chaque nouvelle version du jeu ou d'Any360, recompilez, recopiez ces fichiers et redémarrez la stack. L'image n'a pas
besoin d'être reconstruite.

**Quelle version tourne ?** Au démarrage, le jeu écrit `Any360 <version> (<commit>)` dans son log, par exemple
`Any360 0.1.576 (592aa81)`. Any360 ajoute aussi `| Any360 <version> (<commit>)` au titre de la fenêtre, mais dans le
stream la fenêtre est en plein écran et ce titre n'est pas visible. Sous Linux, le build testé (port dfab703, Any360
0.1.576) gardait d'ailleurs le titre « Crackdown Recompiled ». Le log fait foi :

```sh
grep -h "Any360 0\." /mnt/Main/any360/titles/crackdown/logs/*.log | tail -1
```

`crackdown.toml` règle la fenêtre en 1280x720, ce qui correspond à la sortie virtuelle par défaut du conteneur. Si vous
changez `STREAM_WIDTH` / `STREAM_HEIGHT`, changez aussi `window_width` / `window_height` et `video_mode_*` dans ce
fichier.

## 5. Construire l'image

L'image n'est publiée sur aucun registre : on la construit sur le NAS à partir du dossier `packaging/docker-stream`
du dépôt Any360 (5 à 10 minutes, environ 1 Go téléchargé). Tant que la branche `packaging/docker-stream` n'est pas
fusionnée, ce dossier se trouve dans `F:\Any360\wt-docker-stream\packaging\docker-stream`, et non dans
`F:\Any360\any360`.

**Méthode A : Portainer (rien à taper sur le NAS)**

1. Sur le PC, faites une archive du dossier :

   ```powershell
   tar -cf any360-stream.tar -C F:\Any360\wt-docker-stream\packaging\docker-stream .
   ```

2. Portainer : **Images > Build a new image**. Name : `any360-stream:latest`. Onglet **Upload** : choisissez
   `any360-stream.tar`. Puis **Build the image**.

**Méthode B : Shell TrueNAS**

Copiez le dossier `docker-stream` dans `Main/any360/build/`, puis :

```sh
docker build -t any360-stream:latest /mnt/Main/any360/build/docker-stream
```

Pour vérifier que le GPU fonctionne avant même de déployer :

```sh
docker run --rm --device /dev/dri --entrypoint vulkaninfo any360-stream:latest --summary
```

Vous devez voir `deviceName = Intel(R) Graphics (ADL-N)` (ou proche) et `driverName = Intel open-source Mesa driver`.

## 6. Mémoire : faire de la place (facultatif)

Le jeu devrait avoir besoin de 3 à 4 Gio (estimation : sans GPU, au démarrage, on a mesuré 0,5 Gio). Avec à peu près 2 Gio libres et 2 Gio d'ARC ZFS, cela passe en général, car l'ARC
rend de la mémoire quand on en demande. Si le conteneur est tué faute de mémoire (voir le dépannage) :

- **Le plus simple :** arrêtez Immich le temps de jouer (**Apps > immich > Stop**), ce qui libère environ 1,5 Gio.
- **Limiter l'ARC ZFS** (touche au système, réversible) : **System > Advanced Settings > Init/Shutdown Scripts > Add**,
  Type *Command*, When *Post Init*, Command :

  ```sh
  echo 2147483648 > /sys/module/zfs/parameters/zfs_arc_max
  ```

  (2 Gio). Pour l'appliquer sans redémarrer, lancez la même commande dans le Shell. Pour annuler, supprimez le script et
  écrivez `0` (valeur par défaut) au même endroit.

## 7. Déployer la stack dans Portainer

Portainer : **Stacks > Add stack**, nom `any360-crackdown`, **Web editor**, puis collez ce compose (c'est
`packaging/docker-stream/docker-compose.yml`). Adaptez les chemins `/mnt/Main/...` et les trois GID de l'étape 2.

```yaml
services:
  any360-stream:
    image: any360-stream:latest
    pull_policy: never
    container_name: any360-crackdown
    restart: unless-stopped
    network_mode: host
    devices:
      - /dev/dri:/dev/dri
      - /dev/uinput:/dev/uinput
    device_cgroup_rules:
      - "c 13:* rmw"
    group_add:
      - "44"    # video  (getent group video  on the NAS)
      - "107"   # render (getent group render on the NAS)
      - "105"   # input  (getent group input  on the NAS)
    mem_limit: 4g
    memswap_limit: 4g
    shm_size: 2g
    environment:
      TITLE_NAME: "Crackdown"
      TITLE_EXE: "crackdown"
      TITLE_ARGS: "--game_data_root=/game --user_data_root=/data --crackdown_skip_launcher=true --any360_gpu=true --any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio"
      TITLE_LAUNCH: "on-connect"
      STREAM_WIDTH: "1280"
      STREAM_HEIGHT: "720"
      STREAM_REFRESH: "60"
      TZ: "Europe/Paris"
    volumes:
      - /mnt/Main/any360/titles/crackdown:/title
      - /mnt/Main/any360/games/crackdown:/game:ro
      - /mnt/Main/any360/data/crackdown:/data
      - /mnt/Main/any360/sunshine:/config
      - /mnt/Main/any360/cache:/cache
      - /dev/input:/dev/input
      - /run/udev:/run/udev:ro
```

Cliquez sur **Deploy the stack**.

Ce que fait chaque partie :

- **`network_mode: host`** : Sunshine utilise une dizaine de ports (TCP 47984, 47989, 47990, 48010 et UDP 47998-48000).
  Sur le réseau de l'hôte, il n'y a ni ports à publier ni NAT, donc pas de latence ajoutée. Les événements udev des
  manettes virtuelles arrivent aussi jusqu'au jeu. Avec un réseau bridge, il faudrait publier
  `47984-47990/tcp`, `48010/tcp` et `47998-48010/udp`, et la détection à chaud des manettes ne marcherait plus.
- **`devices`** : `/dev/dri` pour le GPU (rendu Vulkan, composition, encodage Quick Sync), `/dev/uinput` pour que
  Sunshine crée les manettes virtuelles.
- **`/dev/input`, `/run/udev` et `device_cgroup_rules`** : les manettes virtuelles sont créées par le noyau du NAS, donc
  elles apparaissent dans le `/dev/input` de l'hôte. Ces trois lignes permettent au jeu de les voir et de les ouvrir.
- **`mem_limit: 4g`** : si le jeu dépasse 4 Gio, seul le conteneur est tué, jamais Home Assistant ni les autres apps.
- **`shm_size: 2g`** : le runtime place la mémoire de la console émulée dans `/dev/shm`. Les 64 Mo par défaut de Docker
  font planter le jeu dès le démarrage (`Bus error`). Ce n'est qu'un plafond : seule la mémoire réellement utilisée
  compte, et elle reste incluse dans les 4 Gio.
- **`TITLE_LAUNCH: on-connect`** : le jeu démarre quand vous l'ouvrez dans Moonlight et s'arrête quand vous le quittez.
  Il n'occupe donc aucune mémoire quand personne ne joue. Avec `boot`, il démarre avec le conteneur et redémarre s'il
  s'arrête. Si le jeu ne se lance pas depuis Moonlight, passez à `boot` : c'est le mode qui a été testé de bout en
  bout sans client.
- **`TITLE_ARGS`** : les dossiers du jeu et des données. `--any360_gpu=true` et `--any360_sys_groups=...` activent le
  moteur de rendu et les couches système d'Any360. Si Any360 ne peut pas prendre le GPU, le jeu continue avec le rendu
  du runtime ReXGlue (voir le dépannage).
- **`restart: unless-stopped`** : le conteneur repart après un redémarrage du NAS, sauf si vous l'avez arrêté.

Dans **Containers > any360-crackdown > Logs**, vous devez voir quelque chose comme :

```
[any360-stream] GPU render node: /dev/dri/renderD128
[any360-stream] Vulkan devices:
    deviceName = Intel(R) Graphics (ADL-N)
    driverName = Intel open-source Mesa driver
[any360-stream] starting sway (headless, 1280x720@60, renderer gles2)
[any360-stream] Wayland display: wayland-1
[any360-stream] starting Sunshine ...
[any360-stream] the title starts when a Moonlight client opens "Crackdown"
```

Sunshine teste ensuite ses encodeurs : `Found H.264 encoder: h264_vaapi [vaapi]` et `Found HEVC encoder: hevc_vaapi
[vaapi]` confirment l'encodage matériel. Trois messages de Sunshine sont attendus et sans conséquence (vu sur le NAS) :
`Failed to gain CAP_SYS_ADMIN` (capture KMS, inutile ici : la capture passe par Wayland), `Couldn't find any of the
following libraries: [libavahi-common.so.3...]` (pas de découverte automatique, voir l'étape 8) et
`Web UI: [127.0.0.1] -- not authorized` (le healthcheck du conteneur).

## 8. Appairer Moonlight et jouer

1. Ouvrez l'interface de Sunshine : **`https://IP-DU-NAS:47990`**. Le navigateur prévient que le certificat est
   auto-signé : acceptez. Au premier accès, créez un nom d'utilisateur et un mot de passe. On peut aussi les fixer avec
   les variables `SUNSHINE_USER` / `SUNSHINE_PASSWORD` du compose.
   Si l'interface répond `The request was blocked by CSRF protection`, c'est que l'adresse tapée n'est pas dans la
   liste que le conteneur donne à Sunshine (option `csrf_allowed_origins`, réécrite à chaque démarrage, voir la ligne
   `web UI origins:` du log). Par défaut elle contient `https://<IP>:47990` pour chaque adresse IP du NAS. Pour un nom
   (`https://truenas.local:47990`) ou un proxy, ajoutez au compose la variable `SUNSHINE_WEB_ORIGINS` avec la liste
   complète, séparée par des virgules, et redéployez.
2. Dans Moonlight, ajoutez le NAS **à la main** avec son adresse IP (bouton **+** / *Ajouter un hôte*). La découverte
   automatique ne fonctionne pas, car le conteneur n'a pas d'Avahi.
3. Moonlight affiche un **code PIN** à 4 chiffres. Dans l'interface Sunshine, onglet **PIN**, saisissez-le avec un nom
   pour l'appareil, puis **Send**. L'appairage est enregistré dans `Main/any360/sunshine` et survit aux redémarrages.
4. Dans Moonlight, ouvrez l'hôte : l'application **Crackdown** apparaît. Lancez-la. Le premier démarrage est plus long,
   le temps de compiler les shaders. Ils sont ensuite en cache dans `Main/any360/cache` et `Main/any360/data`.
5. Pour quitter, utilisez le menu de Moonlight (*Quitter l'application*) : le jeu s'arrête. *Se déconnecter* laisse le
   jeu tourner, et vous pouvez le reprendre.

### Réglages Moonlight conseillés

- Résolution **720p**, **60 FPS** (le jeu tourne plutôt à 25-35 images/s sur le N100 ; 60 garde la latence basse),
  débit **10 à 15 Mbit/s**.
- Codec **HEVC** si le client le décode bien, sinon H.264. L'encodage se fait en Quick Sync dans les deux cas.
- Client en **Ethernet** ou en Wi-Fi 5 GHz.

### Clients

- **PC Windows / macOS / Linux :** Moonlight (moonlight-stream.org). Les manettes USB/Bluetooth du PC sont transmises.
- **TV Android / Google TV / Shield :** Moonlight sur le Play Store. Manette Bluetooth appairée à la TV.
- **TV LG (webOS) / Samsung (Tizen) :** pas d'appli officielle. Il existe des portages communautaires (moonlight-tv
  pour LG via Homebrew Channel, Moonlight pour Tizen). Le plus simple reste souvent un boîtier Android TV ou une Shield.
- **Téléphone / tablette :** Moonlight sur Android et iOS. Une manette Bluetooth (Xbox, DualSense) ou une manette à
  clipser est conseillée : les contrôles tactiles virtuels de Moonlight ne conviennent pas à ce type de jeu.
- **Steam Deck :** Moonlight en Flatpak (mode Bureau, Discover), puis ajouté à Steam.

### Manette

La manette se branche sur le **client**. Moonlight la transmet à Sunshine, qui crée une manette virtuelle de type Xbox
sur le NAS ; le jeu la voit comme une manette Xbox 360. Le **clavier et la souris** de Moonlight passent par sway
(backend libinput) jusqu'à la fenêtre du jeu ; les logs du conteneur indiquent `starting sway (backends
headless,libinput, ...)`. Une manette reste le plus confortable.

## 9. Dépannage

Toutes les commandes se lancent dans le Shell TrueNAS. Le conteneur s'appelle `any360-crackdown`. Les logs utiles :

- `docker logs any360-crackdown` : démarrage, GPU, compositeur, Sunshine ;
- `Main/any360/sunshine/sunshine.log` : Sunshine (capture, encodeur, clients) ;
- `Main/any360/sunshine/title-launch.log` : la sortie du jeu lancé par Moonlight ;
- `Main/any360/titles/crackdown/logs/` : les logs du jeu (runtime, Vulkan, images par seconde).

### Pas de périphérique Vulkan / le jeu se ferme tout de suite

```sh
docker exec any360-crackdown ls -l /dev/dri
docker exec any360-crackdown vulkaninfo --summary
docker exec any360-crackdown vulkaninfo | grep maxStorageBufferRange
```

- `/dev/dri` vide dans le conteneur : la ligne `devices: - /dev/dri:/dev/dri` manque, ou le GPU n'est pas visible sur
  l'hôte (étape 2).
- `vulkaninfo` ne montre que `llvmpipe` : le conteneur ne voit pas le GPU, et le jeu tourne alors en rendu logiciel,
  ce qui est inutilisable. Vérifiez `/dev/dri` comme ci-dessus.
- **`maxStorageBufferRange`** doit valoir au moins **536870912** (512 Mio) pour le moteur de rendu d'Any360. En dessous,
  les logs du jeu affichent `Any360: GPU binding failed, the runtime's GPU stays: renderer: devices with a storage
  buffer range under 512 MB are not handled yet`, et le jeu continue avec le rendu du runtime ReXGlue. C'est ce qui se
  passe avec llvmpipe (128 Mio). Le pilote Intel ANV devrait annoncer 1 Gio ou plus : vérifiez la ligne
  `Any360: Vulkan device ...` dans les logs du jeu, qui doit nommer le GPU Intel.
- `Entrypoint XEX not found: /game/default.xex` dans les logs du jeu : le dataset `games/crackdown` est sensible à la
  casse (étape 3). Recréez-le en *Insensitive* et recopiez les fichiers.
- `error while loading shared libraries` dans `title-launch.log` : un fichier de l'étape 4 manque dans
  `Main/any360/titles/crackdown`.
- `Permission denied` sur l'exécutable : `chmod +x` (étape 4).
- `Bus error` (statut 135) dans `title-launch.log` : `/dev/shm` est trop petit, il manque la ligne `shm_size: 2g` du
  compose.

### Moonlight se connecte mais l'image est noire

- Le jeu a-t-il démarré ? Regardez `title-launch.log` et `titles/crackdown/logs/`. Une erreur de chemin vers les
  fichiers du jeu y apparaît (vérifiez que `/game/default.xex` existe : `docker exec any360-crackdown ls /game`).
- Capture : dans `sunshine.log`, cherchez `wlr` ou `Unable to`. La capture passe par le compositeur sway (`capture =
  wlr` dans `sunshine.conf`).
- Encodeur : `docker exec any360-crackdown vainfo --display drm --device /dev/dri/renderD128` doit lister
  `VAProfileH264Main` avec `VAEntrypointEncSliceLP` ou `VAEntrypointEncSlice`. Si l'encodage matériel échoue, mettez
  `encoder = software` dans `Main/any360/sunshine/sunshine.conf` pour tester (plus lent, mais cela isole le problème).
  Les messages du noyau sur le firmware HuC aident aussi : `dmesg | grep -iE 'huc|guc'`.
- Après avoir modifié `sunshine.conf`, redémarrez le conteneur. Supprimer `sunshine.conf` le fait réécrire avec les
  valeurs par défaut au démarrage suivant.

### Latence élevée ou saccades

- Réseau d'abord : client en Ethernet, ou Wi-Fi 5 GHz près du routeur. Les statistiques de Moonlight (Ctrl+Alt+Shift+S
  sur PC) séparent le temps réseau, le décodage et les images perdues.
- Baissez le débit (8-10 Mbit/s), essayez H.264 au lieu de HEVC ou l'inverse.
- Le jeu lui-même est limité par le GPU du N100. Des images par seconde basses côté hôte (logs du jeu, ou statistiques
  Moonlight) ne viennent pas du réseau. Une sortie en 1280x720 est le bon compromis.
- Charge du NAS : `docker stats` et l'onglet *Reporting* de TrueNAS. Une indexation Immich, un transcodage Jellyfin ou
  un scrub ZFS en même temps prennent du CPU et du GPU au jeu.

### Plus de mémoire (le conteneur s'arrête tout seul)

```sh
docker inspect any360-crackdown --format '{{.State.OOMKilled}}'
docker stats --no-stream any360-crackdown
dmesg | grep -i -E 'oom|killed process'
```

`OOMKilled` à `true` signifie que le jeu a dépassé 4 Gio. Libérez de la RAM (étape 6 : arrêter Immich, limiter l'ARC) et,
seulement si le NAS en a vraiment la place, montez `mem_limit` / `memswap_limit` à `5g`. Ne dépassez pas ce que
`free -h` montre de disponible avec Home Assistant démarré.

### La manette ne répond pas

- `/dev/uinput` présent sur l'hôte et monté dans le conteneur (étape 2) ?
- Pendant une session, la manette virtuelle doit apparaître : `ls -l /dev/input/by-id/` sur l'hôte et
  `docker exec any360-crackdown ls -l /dev/input` dans le conteneur.
- Si elle apparaît mais que le jeu ne la voit pas, ajoutez `SDL_NO_UDEV: "1"` dans `environment` : le jeu cherche alors
  ses manettes lui-même dans `/dev/input`.
- Les manettes sont détectées à chaud, même branchées après le démarrage du jeu. Si rien ne répond malgré tout,
  quittez puis relancez l'application depuis Moonlight.

### L'interface Sunshine n'est pas joignable

`https://` et non `http://`, port 47990, depuis le réseau local seulement (`origin_web_ui_allowed = lan`). Vérifiez que
le conteneur est *healthy* dans Portainer et qu'aucune autre app n'occupe les ports (étape 2).

## 10. Arrêter ou tout supprimer proprement

**Arrêter le temps de libérer la mémoire :** Portainer > **Stacks > any360-crackdown > Stop this stack**. Le
conteneur ne redémarre plus tout seul tant que vous ne cliquez pas sur **Start this stack**.

**Tout supprimer :**

1. Portainer : **Stacks > any360-crackdown > Delete this stack**.
2. Portainer : **Images**, cochez `any360-stream:latest`, **Remove**. Ou bien `docker image rm any360-stream:latest`.
   `docker builder prune` libère aussi le cache de construction.
3. Supprimez les datasets `Main/any360/...` (**Datasets > any360 > Delete**). Gardez `data/crackdown` si vous voulez
   conserver vos sauvegardes.
4. Si vous les aviez ajoutés : supprimez les scripts *Init/Shutdown* `modprobe uinput` et `zfs_arc_max`, et remettez
   `0` dans `/sys/module/zfs/parameters/zfs_arc_max` (ou redémarrez).
5. Si vous aviez créé un partage SMB pour la copie, supprimez-le.

Il ne reste alors rien du jeu ni du streaming sur le NAS.
