// ---- the menu's pages ------------------------------------------------------------------------------
// Included by settings_overlay.cpp, whose state and helpers they use. The look is lyoko_menu.cpp.

enum class Tongue { English, Spanish, French, Italian };

// The language the game itself is shown in
Tongue MenuTongue() {
    static const Tongue tongue = [] {
        const std::string wanted = RuntimeConfigFile::Language();
        const auto from = [](std::string_view code) {
            return code == "es" ? Tongue::Spanish : code == "fr" ? Tongue::French : code == "it" ? Tongue::Italian : Tongue::English;
        };
        if (wanted != "auto") {
            return from(wanted);
        }
        switch (LyokoHost::SystemTongue()) {
        case LyokoHost::Tongue::Spanish: return Tongue::Spanish;
        case LyokoHost::Tongue::French: return Tongue::French;
        case LyokoHost::Tongue::Italian: return Tongue::Italian;
        default: break;
        }
        return Tongue::English;
    }();
    return tongue;
}

const char* Tr(const char* english, const char* spanish, const char* french, const char* italian) {
    switch (MenuTongue()) {
    case Tongue::Spanish: return spanish;
    case Tongue::French: return french;
    case Tongue::Italian: return italian;
    default: return english;
    }
}

const std::string g_languageAtStart = RuntimeConfigFile::Language();
const std::string g_graphicsApiAtStart = RuntimeConfigFile::GraphicsApi("auto");
const int g_upscalerAtStart = RuntimeConfigFile::Upscaler();
bool g_classicSettings = false;
Clock::time_point g_quitAsked{};

bool RestartPending() {
    return RuntimeConfigFile::Language() != g_languageAtStart || RuntimeConfigFile::GraphicsApi("auto") != g_graphicsApiAtStart ||
           RuntimeConfigFile::Upscaler() != g_upscalerAtStart ||
           LyokoDlssSetup::GetStatus(LyokoDlssSetup::Pack::Dlss).state == LyokoDlssSetup::State::Ready ||
           LyokoDlssSetup::GetStatus(LyokoDlssSetup::Pack::Fsr).state == LyokoDlssSetup::State::Ready;
}

void RestartGame() {
    if (LyokoHost::Relaunch()) {
        ExitForAuroraWindowClose();
    }
}

void DrawRestartRow() {
    if (!RestartPending()) {
        return;
    }
    // a launcher follows the program it started, so it has to start the next one too
    static const bool launcher = std::getenv("RECOMPLAUNCHER") != nullptr;
    const char* label = Tr("Changes waiting for a restart", "Cambios pendientes de reiniciar", "Changements en attente d'un redémarrage",
                           "Modifiche in attesa di riavvio");
    if (launcher) {
        LyokoMenu::Info(label, Tr("Next start", "Próximo inicio", "Prochain lancement", "Prossimo avvio"),
                        Tr("Close the game and open it again.", "Cierra el juego y vuelve a abrirlo.", "Fermez le jeu et relancez-le.",
                           "Chiudi il gioco e riaprilo."));
    } else if (LyokoMenu::Button(label, Tr("Restart now", "Reiniciar ahora", "Redémarrer", "Riavvia ora"),
                                 Tr("Closes the game and opens it again. Anything since the last save is lost.",
                                    "Cierra el juego y lo vuelve a abrir. Se pierde lo que no se haya guardado.",
                                    "Ferme le jeu et le relance. Ce qui n'est pas sauvegardé est perdu.",
                                    "Chiude il gioco e lo riapre. Si perde ciò che non è stato salvato."))) {
        RestartGame();
    }
}

void GamePage() {
    if (LyokoMenu::Button(Tr("Continue", "Continuar", "Continuer", "Continua"), "",
                          Tr("Back to the game. It stays paused while this menu is open.",
                             "Vuelve al juego. Está en pausa mientras este menú está abierto.",
                             "Retour au jeu. Il est en pause tant que ce menu est ouvert.",
                             "Torna al gioco. Resta in pausa finché questo menu è aperto."))) {
        SetTopBarVisible(false);
    }
    static constexpr std::array<const char*, 5> kCodes{"auto", "en", "fr", "es", "it"};
#if defined(_WIN32)
    const char* const systemLanguage = Tr("Windows language", "El de Windows", "Celle de Windows", "Quella di Windows");
#else
    const char* const systemLanguage = Tr("System language", "El del sistema", "Celle du système", "Quella del sistema");
#endif
    const std::array<const char*, 5> names{systemLanguage, "English", "Français",
                                           "Español", "Italiano"};
    int language = 0;
    for (int i = 0; i < 5; ++i) {
        if (RuntimeConfigFile::Language() == kCodes[static_cast<size_t>(i)]) language = i;
    }
    if (LyokoMenu::Choice(Tr("Language", "Idioma", "Langue", "Lingua"), &language, names,
                          Tr("Texts and voices of the game, and this menu. Applies after a restart.",
                             "Textos y voces del juego, y este menú. Se aplica al reiniciar.",
                             "Textes et voix du jeu, et ce menu. S'applique après un redémarrage.",
                             "Testi e voci del gioco, e questo menu. Si applica dopo il riavvio."))) {
        RuntimeConfigFile::SetLanguage(kCodes[static_cast<size_t>(language)]);
    }
    if (LyokoMenu::Toggle(Tr("Show frames per second", "Mostrar fotogramas por segundo", "Afficher les images par seconde",
                             "Mostra i fotogrammi al secondo"),
                          &g_showFps, Tr("A small counter in the top right corner.", "Un contador pequeño en la esquina superior derecha.",
                                         "Un petit compteur en haut à droite.", "Un piccolo contatore in alto a destra."))) {
        RuntimeConfigFile::SetShowFps(g_showFps);
    }
    DrawRestartRow();
    const bool asked = Clock::now() - g_quitAsked < std::chrono::seconds(4);
    if (LyokoMenu::Button(Tr("Quit the game", "Salir del juego", "Quitter le jeu", "Esci dal gioco"),
                          asked ? Tr("Again to confirm", "Otra vez para confirmar", "Encore pour confirmer", "Di nuovo per confermare") : "",
                          Tr("Anything since the last save is lost.", "Se pierde lo que no se haya guardado.",
                             "Ce qui n'est pas sauvegardé est perdu.", "Si perde ciò che non è stato salvato."))) {
        if (asked) {
            ExitForAuroraWindowClose();
        }
        g_quitAsked = Clock::now();
    }
}

void PicturePage() {
    LyokoMenu::Section(Tr("SCREEN", "PANTALLA", "ÉCRAN", "SCHERMO"));
    g_displayMode = static_cast<int>(aurora_get_display_mode());
    const std::array<const char*, 3> modes{Tr("Window", "Ventana", "Fenêtre", "Finestra"),
                                           Tr("Borderless", "Sin bordes", "Sans bordure", "Senza bordi"),
                                           Tr("Exclusive", "Exclusiva", "Exclusif", "Esclusivo")};
    if (LyokoMenu::Choice(Tr("Mode", "Modo", "Mode", "Modalità"), &g_displayMode, modes,
                          Tr("Borderless fills the screen and lets you switch to other programs at once. Alt+Enter also changes it.",
                             "Sin bordes llena la pantalla y deja cambiar de programa al momento. También se cambia con Alt+Intro.",
                             "Sans bordure remplit l'écran et permet de changer de programme aussitôt. Alt+Entrée le change aussi.",
                             "Senza bordi riempie lo schermo e permette di cambiare subito programma. Si cambia anche con Alt+Invio."))) {
        const auto mode = static_cast<AuroraDisplayMode>(g_displayMode);
        aurora_set_display_mode(mode);
        if (aurora_get_display_mode() == mode) {
            RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(g_displayMode)]));
        } else {
            g_displayMode = static_cast<int>(aurora_get_display_mode());
        }
    }
    int shape = g_widescreen ? 0 : 1;
    const std::array<const char*, 2> shapes{Tr("Widescreen", "Panorámico", "Panoramique", "Panoramico"), Tr("Original 4:3", "Original 4:3", "4:3 d'origine", "4:3 originale")};
    if (LyokoMenu::Choice(Tr("Picture", "Formato", "Format", "Formato"), &shape, shapes,
                          Tr("Widescreen shows more of the world to the sides. Videos and painted scenes stay 4:3.",
                             "El panorámico enseña más escenario a los lados. Los vídeos y las escenas pintadas siguen en 4:3.",
                             "Le panoramique montre plus de décor sur les côtés. Les vidéos et les décors peints restent en 4:3.",
                             "Il panoramico mostra più scenario ai lati. I video e le scene dipinte restano in 4:3."))) {
        g_widescreen = shape == 0;
        LyokoVideo::SetWidescreen(g_widescreen);
        RuntimeConfigFile::SetWidescreen(g_widescreen);
    }
    if (g_widescreen) {
        bool corners = RuntimeConfigFile::HudInCorners();
        if (LyokoMenu::Toggle(Tr("Life and points in the corners", "Vida y puntos en las esquinas", "Vie et points dans les coins", "Vita e punti negli angoli"), &corners,
                              Tr("At the sides of a wide screen. Off leaves them where the original picture ends.",
                                 "A los lados de la pantalla panorámica. Sin esto se quedan donde acaba la imagen original.",
                                 "Sur les côtés de l'écran large. Sinon, ils restent là où finit l'image d'origine.",
                                 "Ai lati dello schermo panoramico. Altrimenti restano dove finisce l'immagine originale."))) {
            LyokoVideo::SetHudInCorners(corners);
            RuntimeConfigFile::SetHudInCorners(corners);
        }
    }
    if (LyokoMenu::Toggle("VSync", &g_vsync,
                          Tr("Avoids torn frames. A screen with G-SYNC or FreeSync does not need it.",
                             "Evita que la imagen se corte. Con una pantalla G-SYNC o FreeSync no hace falta.",
                             "Évite les images déchirées. Inutile avec un écran G-SYNC ou FreeSync.",
                             "Evita che l'immagine si spezzi. Con uno schermo G-SYNC o FreeSync non serve."))) {
        aurora_enable_vsync(g_vsync);
        RuntimeConfigFile::SetVsync(g_vsync);
    }

    LyokoMenu::Section(Tr("RENDERING", "DIBUJO", "RENDU", "RENDERING"));
#if defined(_WIN32)
    static constexpr std::array<const char*, 3> kApis{"auto", "d3d12", "vulkan"};
    const std::array<const char*, 3> apiNames{Tr("Automatic", "Automática", "Automatique", "Automatica"), "Direct3D 12", "Vulkan"};
#elif defined(__APPLE__)
    static constexpr std::array<const char*, 2> kApis{"auto", "metal"};
    const std::array<const char*, 2> apiNames{Tr("Automatic", "Automática", "Automatique", "Automatica"), "Metal"};
#else
    static constexpr std::array<const char*, 2> kApis{"auto", "vulkan"};
    const std::array<const char*, 2> apiNames{Tr("Automatic", "Automática", "Automatique", "Automatica"), "Vulkan"};
#endif
    int api = 0;
    for (size_t i = 0; i < kApis.size(); ++i) {
        if (RuntimeConfigFile::GraphicsApi("auto") == kApis[i]) api = static_cast<int>(i);
    }
    const std::string apiHelp = std::string(Tr("Now: ", "Ahora: ", "Actuellement : ", "Adesso: ")) + GraphicsApiDisplayName() +
        Tr(". Automatic is Direct3D 12. DLSS, FSR and Frame Generation need it; Vulkan can suit other cards better. Applies after a restart.",
           ". Automática es Direct3D 12. DLSS, FSR y Frame Generation lo necesitan; Vulkan puede ir mejor en otras tarjetas. Se aplica al reiniciar.",
           ". Automatique correspond à Direct3D 12, requis par le DLSS, le FSR et Frame Generation ; Vulkan peut mieux convenir à d'autres cartes. S'applique après un redémarrage.",
           ". Automatica è Direct3D 12, richiesto da DLSS, FSR e Frame Generation; Vulkan può andare meglio su altre schede. Si applica dopo il riavvio.");
    if (LyokoMenu::Choice(Tr("Graphics API", "API gráfica", "API graphique", "API grafica"), &api, apiNames, apiHelp.c_str())) {
        RuntimeConfigFile::SetGraphicsApi(kApis[static_cast<size_t>(api)]);
    }
    std::array<const char*, kResolutions.size()> resolutions{};
    int resolution = 0;
    for (size_t i = 0; i < kResolutions.size(); ++i) {
        resolutions[i] = i == 0 ? Tr("Like the screen", "La de la pantalla", "Celle de l'écran", "Quella dello schermo")
                       : i == 1 ? Tr("1x (Wii)", "1x (Wii)", "1x (Wii)", "1x (Wii)")
                                : kResolutions[i].label;
        if (std::fabs(kResolutions[i].scale - g_resolutionScale) < 0.001f) resolution = static_cast<int>(i);
    }
    const size_t allowed = IsHighFrameRateMode() ? kResolutions.size() - 2 : kResolutions.size();
    if (LyokoMenu::Choice(Tr("Resolution", "Resolución", "Résolution", "Risoluzione"), &resolution, std::span(resolutions.data(), allowed),
                          Tr("The screen's own is the sharpest and the one the picture is tuned for.",
                             "La de la pantalla es la más nítida y para la que está ajustada la imagen.",
                             "Celle de l'écran est la plus nette, et celle pour laquelle l'image est réglée.",
                             "Quella dello schermo è la più nitida, e quella per cui l'immagine è regolata."))) {
        SetResolutionScale(kResolutions[static_cast<size_t>(resolution)].scale);
    }
    bool soft = !g_disableCopyFilter;
    if (LyokoMenu::Toggle(Tr("The console's softening", "Suavizado de la consola", "Adoucissement de la console", "Ammorbidimento della console"), &soft,
                          Tr("The Wii blurred the picture for old televisions. Off is sharper.",
                             "La Wii difuminaba la imagen para los televisores antiguos. Sin él se ve más nítido.",
                             "La Wii floutait l'image pour les vieux téléviseurs. Sans lui, c'est plus net.",
                             "La Wii sfocava l'immagine per i vecchi televisori. Senza è più nitida."))) {
        g_disableCopyFilter = !soft;
        GX_SYNC_INLINE();
        aurora_set_disable_copy_filter(g_disableCopyFilter);
        RuntimeConfigFile::SetDisableCopyFilter(g_disableCopyFilter);
    }
    DrawRestartRow();
}

void TexturesPage() {
    const LyokoTextures::Status status = LyokoTextures::GetStatus();
    if (status.state == LyokoTextures::State::Ready) {
        bool enabled = status.enabled;
        if (LyokoMenu::Toggle(Tr("HD textures", "Texturas HD", "Textures HD", "Texture HD"), &enabled,
                              Tr("The game's own textures with four times the detail. Changes at once, so you can compare.",
                                 "Las texturas del juego con cuatro veces más resolución. Cambia al momento, así puedes comparar.",
                                 "Les textures du jeu en résolution quadruplée. Le changement est immédiat, pour comparer.",
                                 "Le texture del gioco a risoluzione quadrupla. Cambia subito, così puoi confrontare."))) {
            LyokoTextures::SetEnabled(enabled);
        }
        return;
    }
    if (status.state == LyokoTextures::State::Building) {
        char text[96];
        if (status.total == 0) {
            std::snprintf(text, sizeof(text), "%s", Tr("Reading the disc", "Leyendo el disco", "Lecture du disque", "Lettura del disco"));
        } else if (status.secondsLeft > 0.0f) {
            std::snprintf(text, sizeof(text), "%u / %u    %d:%02d", status.done, status.total, static_cast<int>(status.secondsLeft) / 60,
                          static_cast<int>(status.secondsLeft) % 60);
        } else {
            std::snprintf(text, sizeof(text), "%u / %u", status.done, status.total);
        }
        LyokoMenu::Progress(Tr("Making the textures", "Creando las texturas", "Création des textures", "Creazione delle texture"),
                            status.total != 0 ? static_cast<float>(status.done) / static_cast<float>(status.total) : 0.0f, text,
                            Tr("You can go on playing; it may run a little slower until this ends.",
                               "Puedes seguir jugando; quizá vaya algo más lento hasta que acabe.",
                               "Vous pouvez continuer à jouer ; le jeu peut ralentir un peu jusqu'à la fin.",
                               "Puoi continuare a giocare; potrebbe andare un po' più lento fino alla fine."));
        if (LyokoMenu::Button(Tr("Stop", "Detener", "Arrêter", "Interrompi"), "",
                              Tr("What is already made is kept and next time it goes on from there.",
                                 "Lo ya creado se conserva y la próxima vez continúa desde ahí.",
                                 "Ce qui est déjà fait est conservé et la suite reprendra de là.",
                                 "Ciò che è già fatto resta e la prossima volta riprende da lì."))) {
            LyokoTextures::Cancel();
        }
        return;
    }
    if (LyokoMenu::Button(Tr("Make the HD textures", "Crear las texturas HD", "Créer les textures HD", "Crea le texture HD"),
                          Tr("1.4 GB", "1,4 GB", "1,4 Go", "1,4 GB"),
                          status.canBuild
                              ? Tr("An AI on your graphics card enlarges the textures of your own disc. Once, a few minutes, and from then on they can be switched here.",
                                   "Una IA amplía en tu tarjeta gráfica las texturas de tu propio disco. Se hace una vez, tarda unos minutos y luego se activan y desactivan aquí.",
                                   "Une IA agrandit sur votre carte graphique les textures de votre propre disque. Une seule fois, quelques minutes, puis elles s'activent ici.",
                                   "Un'IA ingrandisce sulla tua scheda grafica le texture del tuo disco. Una sola volta, qualche minuto, poi si attivano qui.")
                              : Tr("The upscale folder is missing next to the game.", "Falta la carpeta upscale junto al juego.",
                                   "Le dossier upscale manque à côté du jeu.", "Manca la cartella upscale accanto al gioco."),
                          status.canBuild)) {
        LyokoTextures::SetEnabled(true);
        LyokoTextures::Build();
    }
    if (!status.error.empty()) {
        LyokoMenu::Info(Tr("It could not be finished", "No se pudo terminar", "Échec", "Non è stato possibile finire"), "", status.error.c_str());
    }
}

// Which of the two the player gets with the choice made in the menu.
LyokoDlssSetup::Pack WantedPack() {
    const int upscaler = RuntimeConfigFile::Upscaler();
    return upscaler == 2 || (upscaler == 0 && !LyokoDlssSetup::HasNvidia()) ? LyokoDlssSetup::Pack::Fsr : LyokoDlssSetup::Pack::Dlss;
}

// Instead of the rows for quality while the files of NVIDIA or AMD are not there. False when those rows are to be shown.
bool UpscalerSetupRows() {
    using namespace LyokoDlssSetup;
    const Pack pack = WantedPack();
    const bool dlss = pack == Pack::Dlss;
    const Status setup = GetStatus(pack);
    switch (setup.state) {
    case State::Downloading: {
        char text[16];
        std::snprintf(text, sizeof(text), "%d%%", static_cast<int>(setup.fraction * 100.0f));
        LyokoMenu::Progress(dlss ? Tr("Downloading DLSS", "Descargando DLSS", "Téléchargement du DLSS", "Download del DLSS")
                                 : Tr("Downloading FSR", "Descargando FSR", "Téléchargement du FSR", "Download di FSR"),
                            setup.fraction, text,
                            Tr("You can go on playing.", "Puedes seguir jugando.", "Vous pouvez continuer à jouer.", "Puoi continuare a giocare."));
        return true;
    }
    case State::Ready: {
        static bool turnedOn = false;
        if (!turnedOn) {
            turnedOn = true;
            if (g_dlss == 0) {
                g_dlss = 1; // full resolution, like the setup does
                RuntimeConfigFile::SetDlss(g_dlss);
            }
        }
        LyokoMenu::Info(dlss ? Tr("DLSS and Frame Generation", "DLSS y Frame Generation", "DLSS et Frame Generation", "DLSS e Frame Generation")
                             : Tr("FSR and Frame Generation", "FSR y Frame Generation", "FSR et Frame Generation", "FSR e Frame Generation"),
                        Tr("Downloaded", "Descargado", "Téléchargé", "Scaricato"),
                        Tr("Restart the game and choose them here.", "Reinicia el juego y elígelos aquí.", "Relancez le jeu et réglez-les ici.",
                           "Riavvia il gioco e sceglili qui."));
        return true;
    }
    case State::Missing:
        break;
    default:
        return false;
    }
    if (aurora_get_backend() == BACKEND_VULKAN) {
        return false; // the rows say why
    }
    if (dlss) {
        if (LyokoMenu::Button(Tr("Accept the license and add DLSS", "Aceptar la licencia y añadir DLSS", "Accepter la licence et ajouter le DLSS",
                                 "Accetta la licenza e aggiungi il DLSS"),
                              Tr("70 MB", "70 MB", "70 Mo", "70 MB"),
                              Tr("DLSS and Frame Generation, downloaded from NVIDIA. For GeForce RTX; Frame Generation needs an RTX 40 or newer.",
                                 "DLSS y Frame Generation, descargados de NVIDIA. Para GeForce RTX; Frame Generation necesita una RTX 40 o posterior.",
                                 "DLSS et Frame Generation, téléchargés chez NVIDIA. Pour GeForce RTX ; Frame Generation demande une RTX 40 ou plus récente.",
                                 "DLSS e Frame Generation, scaricati da NVIDIA. Per GeForce RTX; Frame Generation richiede una RTX 40 o successiva."))) {
            Download(pack);
        }
        if (LyokoMenu::Button(Tr("Read NVIDIA's license", "Leer la licencia de NVIDIA", "Lire la licence de NVIDIA", "Leggi la licenza di NVIDIA"), "",
                              Tr("Opens it in the browser.", "Se abre en el navegador.", "S'ouvre dans le navigateur.", "Si apre nel browser."))) {
            SDL_OpenURL("https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt");
        }
    } else {
        if (LyokoMenu::Button(Tr("Add FSR", "Añadir FSR", "Ajouter le FSR", "Aggiungi FSR"), Tr("87 MB", "87 MB", "87 Mo", "87 MB"),
                              Tr("FSR and Frame Generation, downloaded from AMD. For any recent card; a Radeon RX 6000 or newer gets FSR 4.",
                                 "FSR y Frame Generation, descargados de AMD. Para cualquier tarjeta reciente; una Radeon RX 6000 o posterior usa FSR 4.",
                                 "FSR et Frame Generation, téléchargés chez AMD. Pour toute carte récente ; une Radeon RX 6000 ou plus récente utilise le FSR 4.",
                                 "FSR e Frame Generation, scaricati da AMD. Per qualsiasi scheda recente; una Radeon RX 6000 o successiva usa FSR 4."))) {
            Download(pack);
        }
        if (LyokoMenu::Button(Tr("Read AMD's license", "Leer la licencia de AMD", "Lire la licence d'AMD", "Leggi la licenza di AMD"), "",
                              Tr("Opens it in the browser.", "Se abre en el navegador.", "S'ouvre dans le navigateur.", "Si apre nel browser."))) {
            SDL_OpenURL("https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/docs/license.md");
        }
    }
    if (!setup.error.empty()) {
        LyokoMenu::Info(Tr("It could not be downloaded", "No se pudo descargar", "Échec du téléchargement", "Download non riuscito"), "", setup.error.c_str());
    }
    return true;
}

void UpscalerRows() {
    const AuroraDlssStatus status = aurora_get_dlss_status();
    const bool interpolating = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)] != 0;
    const bool fsr = status.upscaler == 2 || (status.upscaler == 0 && WantedPack() == LyokoDlssSetup::Pack::Fsr);
    const char* const missing =
        interpolating ? Tr("Turn off frame interpolation to use this.", "Desactiva la interpolación para usarlo.",
                           "Désactivez l'interpolation pour l'utiliser.", "Disattiva l'interpolazione per usarlo.")
        : aurora_get_backend() == BACKEND_VULKAN
            ? Tr("Not available with Vulkan. Choose Direct3D 12 in Picture.", "No disponible con Vulkan. Elige Direct3D 12 en Imagen.",
                 "Indisponible avec Vulkan. Choisissez Direct3D 12 dans Image.", "Non disponibile con Vulkan. Scegli Direct3D 12 in Immagine.")
        : fsr ? Tr("Needs the fsr folder next to the game.", "Necesita la carpeta fsr junto al juego.",
                   "Nécessite le dossier fsr à côté du jeu.", "Richiede la cartella fsr accanto al gioco.")
              : Tr("Needs a GeForce RTX card and the streamline folder next to the game.",
                   "Necesita una tarjeta GeForce RTX y la carpeta streamline junto al juego.",
                   "Nécessite une carte GeForce RTX et le dossier streamline à côté du jeu.",
                   "Richiede una scheda GeForce RTX e la cartella streamline accanto al gioco.");
    const std::array<const char*, 6> qualities{Tr("Off", "No", "Non", "No"),
                                               fsr ? Tr("Native", "Nativa", "Native", "Nativa") : "DLAA",
                                               Tr("Quality", "Calidad", "Qualité", "Qualità"),
                                               Tr("Balanced", "Equilibrado", "Équilibré", "Bilanciato"),
                                               Tr("Performance", "Rendimiento", "Performance", "Prestazioni"),
                                               Tr("Ultra performance", "Ultrarrendimiento", "Ultra performance", "Ultra prestazioni")};
    if (LyokoMenu::Choice(fsr ? "FSR" : "DLSS", &g_dlss, qualities,
                          !status.superResolution || interpolating ? missing
                          : fsr ? Tr("Smooths the edges. Native is the best picture; the others draw fewer pixels.",
                                     "Alisa los bordes. Nativa es la mejor imagen; los demás dibujan menos píxeles.",
                                     "Lisse les contours. Native donne la meilleure image ; les autres dessinent moins de pixels.",
                                     "Ammorbidisce i bordi. Nativa è l'immagine migliore; gli altri disegnano meno pixel.")
                                : Tr("Smooths the edges. DLAA is the best picture; the others draw fewer pixels.",
                                     "Alisa los bordes. DLAA es la mejor imagen; los demás dibujan menos píxeles.",
                                     "Lisse les contours. DLAA donne la meilleure image ; les autres dessinent moins de pixels.",
                                     "Ammorbidisce i bordi. DLAA è l'immagine migliore; gli altri disegnano meno pixel."),
                          status.superResolution && !interpolating)) {
        ApplyDlss();
        RuntimeConfigFile::SetDlss(g_dlss);
    }
    const std::array<const char*, 6> multipliers{Tr("Off", "No", "Non", "No"), "x2  (120)", "x3  (180)", "x4  (240)", "x5  (300)", "x6  (360)"};
    const int most = std::clamp(static_cast<int>(status.maxGeneratedFrames), 1, 5);
    int generated = std::clamp(g_dlssFrameGeneration, 0, most);
    if (LyokoMenu::Choice("Frame Generation", &generated, std::span(multipliers.data(), static_cast<size_t>(most) + 1),
                          status.frameGeneration && !interpolating
                              ? Tr("Adds frames between the 60 of the game: smoother, with a little more delay. Only in the 3D missions.",
                                   "Añade fotogramas entre los 60 del juego: más fluido, con algo más de retardo. Solo en las misiones 3D.",
                                   "Ajoute des images entre les 60 du jeu : plus fluide, avec un peu plus de latence. Seulement dans les missions 3D.",
                                   "Aggiunge fotogrammi tra i 60 del gioco: più fluido, con un po' più di ritardo. Solo nelle missioni 3D.")
                          : status.superResolution && !interpolating && !fsr
                              ? Tr("Needs a GeForce RTX 40 or newer and hardware-accelerated GPU scheduling in Windows.",
                                   "Necesita una GeForce RTX 40 o posterior y la programación de GPU acelerada por hardware en Windows.",
                                   "Nécessite une GeForce RTX 40 ou plus récente et la planification GPU matérielle de Windows.",
                                   "Richiede una GeForce RTX 40 o successiva e la pianificazione GPU hardware di Windows.")
                              : missing,
                          status.frameGeneration && !interpolating)) {
        g_dlssFrameGeneration = generated;
        ApplyDlss();
        RuntimeConfigFile::SetDlssFrameGeneration(static_cast<uint32_t>(g_dlssFrameGeneration));
    }
}

void SpeedPage() {
#if defined(_WIN32)
    LyokoMenu::Section(Tr("DLSS AND FSR", "DLSS Y FSR", "DLSS ET FSR", "DLSS E FSR"));
    const AuroraDlssStatus inUse = aurora_get_dlss_status();
    char fsrName[48];
    std::snprintf(fsrName, sizeof(fsrName), "AMD FSR%s%s", inUse.upscaler == 2 ? " " : "", inUse.upscaler == 2 ? inUse.version : "");
    const std::array<const char*, 3> upscalers{Tr("Automatic", "Automática", "Automatique", "Automatica"), "NVIDIA DLSS", fsrName};
    int upscaler = RuntimeConfigFile::Upscaler();
    static std::string help;
    help = Tr("In use: ", "En uso: ", "Utilisée : ", "In uso: ");
    help += inUse.upscaler == 1 ? "NVIDIA DLSS" : inUse.upscaler == 2 ? fsrName : Tr("none", "ninguna", "aucune", "nessuna");
    help += Tr(". DLSS is for GeForce RTX, FSR for any card. Applies after a restart.",
               ". DLSS es para GeForce RTX y FSR para cualquier tarjeta. Se aplica al reiniciar.",
               ". Le DLSS est réservé aux GeForce RTX, le FSR va avec toutes les cartes. S'applique après redémarrage.",
               ". DLSS è per GeForce RTX, FSR per qualsiasi scheda. Si applica dopo il riavvio.");
    if (LyokoMenu::Choice(Tr("Technology", "Técnica", "Technologie", "Tecnologia"), &upscaler, upscalers, help.c_str())) {
        RuntimeConfigFile::SetUpscaler(upscaler);
    }
    if (!UpscalerSetupRows()) {
        UpscalerRows();
    }
    DrawRestartRow();
#endif

    LyokoMenu::Section(Tr("ANY GRAPHICS CARD", "CUALQUIER TARJETA", "TOUTES LES CARTES", "QUALSIASI SCHEDA"));
    const std::array<const char*, 6> rates{Tr("Off", "No", "Non", "No"), "120 FPS", "180 FPS", "240 FPS", "300 FPS", "360 FPS"};
#if defined(_WIN32)
    const char* const interpolationHelp =
        Tr("Experimental. Draws the scene again between frames. Replaces DLSS and FSR while it is on.",
           "Experimental. Vuelve a dibujar la escena entre fotogramas. Sustituye a DLSS y FSR mientras está activa.",
           "Expérimental. Redessine la scène entre les images. Remplace le DLSS et le FSR tant qu'elle est active.",
           "Sperimentale. Ridisegna la scena tra i fotogrammi. Sostituisce DLSS e FSR mentre è attiva.");
#else
    const char* const interpolationHelp =
        Tr("Experimental. Draws the scene again between frames.",
           "Experimental. Vuelve a dibujar la escena entre fotogramas.",
           "Expérimental. Redessine la scène entre les images.",
           "Sperimentale. Ridisegna la scena tra i fotogrammi.");
#endif
    if (LyokoMenu::Choice(Tr("Frame interpolation", "Interpolación", "Interpolation", "Interpolazione"), &g_frameInterpolationMode, rates,
                          interpolationHelp)) {
        GX_SYNC_INLINE();
        const uint32_t fps = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)];
        aurora_set_frame_interpolation_fps(fps);
        RuntimeConfigFile::SetFrameInterpolationFps(fps);
        LimitResolutionForFrameRate();
        if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_EXCLUSIVE) {
            aurora_set_display_mode(AURORA_DISPLAY_MODE_EXCLUSIVE);
        }
    }
    if (LyokoMenu::Toggle(Tr("Less input delay", "Menos retardo del mando", "Moins de latence", "Meno ritardo dei comandi"), &g_lateTickStart,
                          Tr("Reads the controller about 10 ms later. Turn it off if you notice jerks.",
                             "Lee el mando unos 10 ms más tarde. Desactívalo si notas tirones.",
                             "Lit la manette environ 10 ms plus tard. Désactivez-le en cas d'à-coups.",
                             "Legge il controller circa 10 ms più tardi. Disattivalo se noti scatti."))) {
        VI_HLE_SetLateTickStart(g_lateTickStart);
        RuntimeConfigFile::SetLateTickStart(g_lateTickStart);
    }
    if (LyokoMenu::Toggle(Tr("Never wait for shaders", "No esperar a los shaders", "Ne pas attendre les shaders", "Non aspettare gli shader"),
                          &g_skipUnreadyPipelines,
                          Tr("If one is missing, that object shows up a moment later instead of stopping the game.",
                             "Si falta alguno, ese objeto aparece un instante después en vez de parar el juego.",
                             "S'il en manque un, l'objet apparaît un instant plus tard au lieu de figer le jeu.",
                             "Se ne manca uno, l'oggetto appare un attimo dopo invece di fermare il gioco."))) {
        GX_SYNC_INLINE();
        aurora_set_skip_unready_pipelines(g_skipUnreadyPipelines);
        RuntimeConfigFile::SetSkipUnreadyPipelines(g_skipUnreadyPipelines);
    }
}

// Waiting for a key, a mouse button or a gamepad button
struct Capture {
    bool active = false;
    bool pad = false;
    size_t target = 0; // LyokoKeys::Action or index in kControllerButtons
    const char* label = "";
    bool released = false; // whatever opened it is no longer held
    Clock::time_point deadline{};
} g_capture;

void StartCapture(bool pad, size_t target, const char* label) {
    g_capture = {.active = true, .pad = pad, .target = target, .label = label, .deadline = Clock::now() + std::chrono::seconds(8)};
    if (pad) {
        g_controllerPort = 0;
        BeginRebind(RebindKind::Controller, kControllerButtons[target].padButton, label);
        g_rebind.openPopup = false;
        g_rebind.active = false; // only its way of storing is used
    }
}

void UpdateCapture() {
    if (!g_capture.active) {
        return;
    }
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    const auto mouse = SDL_GetMouseState(nullptr, nullptr);
    if (!g_capture.released) {
        g_capture.released = !LyokoMenu::InputHeld();
    } else if (keys[SDL_SCANCODE_ESCAPE]) {
        g_capture.active = false;
    } else if (keys[SDL_SCANCODE_DELETE]) {
        if (g_capture.pad) {
            CompleteRebind(PAD_NATIVE_BUTTON_DISABLED);
        } else {
            LyokoKeys::Clear(static_cast<LyokoKeys::Action>(g_capture.target));
        }
        g_capture.active = false;
    } else if (g_capture.pad) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(g_rebind.instance);
        for (int i = 0; pad != nullptr && i < SDL_GAMEPAD_BUTTON_COUNT && g_capture.active; ++i) {
            if (SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i))) {
                CompleteRebind(static_cast<uint32_t>(i));
                g_capture.active = false;
            }
        }
        for (const auto axis : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}) {
            if (pad != nullptr && g_capture.active && SDL_GetGamepadAxis(pad, axis) > 16384) {
                CompleteRebind(PADEncodeAxisButton(axis, false));
                g_capture.active = false;
            }
        }
    } else {
        const auto action = static_cast<LyokoKeys::Action>(g_capture.target);
        for (int i = 1; i < count && g_capture.active; ++i) {
            if (keys[i] && i != SDL_SCANCODE_F10) {
                LyokoKeys::SetKey(action, i);
                g_capture.active = false;
            }
        }
        for (int button = 1; button <= 5 && g_capture.active; ++button) {
            if ((mouse & SDL_BUTTON_MASK(button)) != 0) {
                LyokoKeys::SetMouse(action, button);
                g_capture.active = false;
            }
        }
    }
    if (Clock::now() > g_capture.deadline) {
        g_capture.active = false;
    }
}

const char* PadButtonName(uint32_t native) {
    static constexpr auto kPlayStation = std::to_array<std::pair<uint32_t, const char*>>({
        {SDL_GAMEPAD_BUTTON_SOUTH, "Cross"}, {SDL_GAMEPAD_BUTTON_EAST, "Circle"}, {SDL_GAMEPAD_BUTTON_WEST, "Square"},
        {SDL_GAMEPAD_BUTTON_NORTH, "Triangle"}, {SDL_GAMEPAD_BUTTON_BACK, "Create"}, {SDL_GAMEPAD_BUTTON_START, "Options"},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "L1"}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "R1"},
    });
    static constexpr auto kXbox = std::to_array<std::pair<uint32_t, const char*>>({
        {SDL_GAMEPAD_BUTTON_SOUTH, "A"}, {SDL_GAMEPAD_BUTTON_EAST, "B"}, {SDL_GAMEPAD_BUTTON_WEST, "X"},
        {SDL_GAMEPAD_BUTTON_NORTH, "Y"}, {SDL_GAMEPAD_BUTTON_BACK, "View"}, {SDL_GAMEPAD_BUTTON_START, "Menu"},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "LB"}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "RB"},
    });
    bool playStation = false;
    if (const int index = PADGetIndexForPort(0); index >= 0) {
        if (auto* pad = PADGetSDLGamepadForIndex(static_cast<u32>(index))) {
            const SDL_GamepadType type = SDL_GetGamepadType(pad);
            playStation = type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
        }
    }
    if (playStation && MenuTongue() == Tongue::Spanish) {
        switch (native) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return "Cruz";
        case SDL_GAMEPAD_BUTTON_EAST: return "Círculo";
        case SDL_GAMEPAD_BUTTON_WEST: return "Cuadrado";
        case SDL_GAMEPAD_BUTTON_NORTH: return "Triángulo";
        default: break;
        }
    }
    for (const auto& [button, name] : playStation ? kPlayStation : kXbox) {
        if (button == native) return name;
    }
    if (PADIsAxisButton(native)) {
        if (PADAxisButtonIdentity(native) == PADAxisButtonIdentity(PADEncodeAxisButton(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, false))) {
            return playStation ? "L2" : "LT";
        }
        if (PADAxisButtonIdentity(native) == PADAxisButtonIdentity(PADEncodeAxisButton(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, false))) {
            return playStation ? "R2" : "RT";
        }
    }
    switch (native) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Tr("D-pad up", "Cruceta arriba", "Croix haut", "Croce su");
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Tr("D-pad down", "Cruceta abajo", "Croix bas", "Croce giù");
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Tr("D-pad left", "Cruceta izquierda", "Croix gauche", "Croce sinistra");
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Tr("D-pad right", "Cruceta derecha", "Croix droite", "Croce destra");
    default: break;
    }
    if (native == PAD_NATIVE_BUTTON_DISABLED || native == PAD_NATIVE_BUTTON_INVALID) {
        return Tr("None", "Ninguno", "Aucun", "Nessuno");
    }
    return NativeButtonForValue(native).label;
}

std::string KeyLabel(LyokoKeys::Action action) {
    const LyokoKeys::Binding binding = LyokoKeys::Get(action);
    std::string text;
    switch (binding.key) {
    case 0: break;
    case SDL_SCANCODE_SPACE: text = Tr("Space", "Espacio", "Espace", "Spazio"); break;
    case SDL_SCANCODE_RETURN: text = Tr("Enter", "Intro", "Entrée", "Invio"); break;
    case SDL_SCANCODE_BACKSPACE: text = Tr("Backspace", "Retroceso", "Retour arrière", "Backspace"); break;
    case SDL_SCANCODE_LSHIFT: text = Tr("Left Shift", "Mayús izq.", "Maj gauche", "Maiusc sin."); break;
    case SDL_SCANCODE_RSHIFT: text = Tr("Right Shift", "Mayús der.", "Maj droite", "Maiusc des."); break;
    case SDL_SCANCODE_LCTRL: text = Tr("Left Ctrl", "Ctrl izq.", "Ctrl gauche", "Ctrl sin."); break;
    case SDL_SCANCODE_RCTRL: text = Tr("Right Ctrl", "Ctrl der.", "Ctrl droite", "Ctrl des."); break;
    case SDL_SCANCODE_HOME: text = Tr("Home", "Inicio", "Origine", "Inizio"); break;
    case SDL_SCANCODE_UP: text = Tr("Up arrow", "Flecha arriba", "Flèche haut", "Freccia su"); break;
    case SDL_SCANCODE_DOWN: text = Tr("Down arrow", "Flecha abajo", "Flèche bas", "Freccia giù"); break;
    case SDL_SCANCODE_LEFT: text = Tr("Left arrow", "Flecha izquierda", "Flèche gauche", "Freccia sinistra"); break;
    case SDL_SCANCODE_RIGHT: text = Tr("Right arrow", "Flecha derecha", "Flèche droite", "Freccia destra"); break;
    default: // the letter this keyboard has there
        text = SDL_GetKeyName(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(binding.key), SDL_KMOD_NONE, false));
        break;
    }
    if (binding.mouse != 0) {
        text += text.empty() ? "" : "  /  ";
        text += binding.mouse == SDL_BUTTON_LEFT     ? Tr("Left click", "Clic izquierdo", "Clic gauche", "Clic sinistro")
                : binding.mouse == SDL_BUTTON_RIGHT  ? Tr("Right click", "Clic derecho", "Clic droit", "Clic destro")
                : binding.mouse == SDL_BUTTON_MIDDLE ? Tr("Middle click", "Clic central", "Clic central", "Clic centrale")
                                                     : (Tr("Mouse ", "Ratón ", "Souris ", "Mouse ") + std::to_string(binding.mouse)).c_str();
    }
    return text.empty() ? Tr("None", "Ninguna", "Aucune", "Nessuno") : text;
}

void ControlsPage() {
    const char* const bindHelp = Tr("Choose it and then press what you want to use. Delete leaves it empty.",
                                    "Elígelo y pulsa lo que quieras usar. Supr lo deja vacío.",
                                    "Choisissez-la puis appuyez sur ce que vous voulez utiliser. Suppr la laisse vide.",
                                    "Sceglila e poi premi ciò che vuoi usare. Canc la lascia vuota.");
    // as the game and its manual call them
    const std::array<const char*, LyokoKeys::Count> actions{
        Tr("Move left", "Mover a la izquierda", "Aller à gauche", "Muovi a sinistra"),
        Tr("Move right", "Mover a la derecha", "Aller à droite", "Muovi a destra"),
        Tr("Move forward", "Avanzar", "Avancer", "Avanza"),
        Tr("Move back", "Retroceder", "Reculer", "Indietreggia"),
        Tr("Jump, confirm", "Saltar, confirmar", "Sauter, valider", "Salta, conferma"),
        Tr("Shoot, lock on", "Disparar, fijar", "Tirer, verrouiller", "Spara, aggancia"),
        Tr("Attack", "Atacar", "Attaquer", "Attacca"),
        Tr("Swing the remote", "Sacudir el mando", "Secouer la manette", "Scuoti il telecomando"),
        Tr("Guard", "Cubrirse", "Se protéger", "Parata"),
        Tr("Power", "Poder", "Pouvoir", "Potere"),
        Tr("D-pad left", "Cruceta izquierda", "Croix gauche", "Croce sinistra"),
        Tr("D-pad right", "Cruceta derecha", "Croix droite", "Croce destra"),
        Tr("D-pad up", "Cruceta arriba", "Croix haut", "Croce su"),
        Tr("D-pad down", "Cruceta abajo", "Croix bas", "Croce giù"),
        "1", "2",
        Tr("Pause (+)", "Pausa (+)", "Pause (+)", "Pausa (+)"),
        Tr("Minus (-)", "Menos (-)", "Moins (-)", "Meno (-)"),
        "HOME",
    };
    using namespace LyokoKeys;
    // kControllerButtons order: a b x y start z l r up down left right
    static constexpr std::array<Action, PAD_BUTTON_COUNT> kPadActions{Jump, Shoot, Power, Attack, Pause, Swing, Guard, Shoot, Up, Down, Left, Right};

    const int32_t assigned = PADGetIndexForPort(0);
    LyokoMenu::Section(Tr("GAMEPAD", "MANDO", "MANETTE", "CONTROLLER"));
    if (assigned < 0) {
        LyokoMenu::Info(Tr("No gamepad", "Sin mando", "Aucune manette", "Nessun controller"), "",
                        Tr("Connect one and it is detected at once.", "Conecta uno y se detecta al momento.",
                           "Branchez-en une, elle est détectée aussitôt.", "Collegane uno e viene rilevato subito."));
    } else {
        std::vector<std::string> names;
        std::vector<const char*> options;
        for (uint32_t i = 0; i < PADCount(); ++i) names.push_back(ControllerLabel(i));
        for (const auto& name : names) options.push_back(name.c_str());
        int chosen = assigned;
        if (LyokoMenu::Choice(Tr("Gamepad in use", "Mando en uso", "Manette utilisée", "Controller in uso"), &chosen, options,
                              Tr("The one that plays, if there are several.", "El que juega, si hay varios.",
                                 "Celle qui joue, s'il y en a plusieurs.", "Quello che gioca, se ce ne sono diversi."))) {
            PADSetPortForIndex(static_cast<uint32_t>(chosen), 0);
            g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
            ApplyConfiguredMappings();
        }
    }
    if (LyokoMenu::Toggle(Tr("Vibration", "Vibración", "Vibration", "Vibrazione"), &g_rumbleEnabled, "")) {
        PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
        RuntimeConfigFile::SetRumbleEnabled(g_rumbleEnabled);
        if (!g_rumbleEnabled) {
            constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD,
                                                                        PAD_MOTOR_STOP_HARD};
            PADControlAllMotors(stopAll.data());
        }
    }
    const bool hasMotion = MotionTrick::PortHasMotion(0);
    bool motion = RuntimeConfigFile::MotionControls();
    if (LyokoMenu::Toggle(Tr("Gamepad gyroscope", "Giroscopio del mando", "Gyroscope de la manette", "Giroscopio del controller"), &motion,
                          hasMotion ? Tr("Swing the pad to strike and tilt it to keep Yumi's balance. Off, the buttons and the left stick do it.",
                                         "Sacude el mando para golpear e inclínalo para el equilibrio de Yumi. Apagado, lo hacen los botones y el stick izquierdo.",
                                         "Secouez la manette pour frapper, inclinez-la pour l'équilibre de Yumi. Désactivé, les boutons et le stick gauche s'en chargent.",
                                         "Scuoti il controller per colpire e inclinalo per l'equilibrio di Yumi. Disattivato, lo fanno i pulsanti e la levetta sinistra.")
                                    : Tr("This gamepad has no motion sensors. A DualSense or DualShock 4 does.",
                                         "Este mando no tiene sensores de movimiento. Un DualSense o un DualShock 4 sí.",
                                         "Cette manette n'a pas de capteurs de mouvement. Une DualSense ou une DualShock 4 en a.",
                                         "Questo controller non ha sensori di movimento. Un DualSense o un DualShock 4 sì."),
                          hasMotion)) {
        RuntimeConfigFile::SetMotionControls(motion);
    }
    if (hasMotion && motion) {
        bool aim = RuntimeConfigFile::MotionAim();
        if (LyokoMenu::Toggle(Tr("Aim by turning the pad", "Apuntar girando el mando", "Viser en tournant la manette", "Mira ruotando il controller"), &aim,
                              Tr("Off, only the right stick moves the pointer.", "Apagado, el puntero solo se mueve con el stick derecho.",
                                 "Désactivé, seul le stick droit déplace le pointeur.", "Disattivato, il puntatore si muove solo con la levetta destra."))) {
            RuntimeConfigFile::SetMotionAim(aim);
        }
        int speed = RuntimeConfigFile::MotionAimSpeed();
        if (aim && LyokoMenu::Slider(Tr("Aim speed, turning the pad", "Velocidad al apuntar, girando el mando", "Vitesse de visée, en tournant la manette",
                                        "Velocità di mira, ruotando il controller"),
                                     &speed, 1, 5, 1, "", "")) {
            RuntimeConfigFile::SetMotionAimSpeed(speed);
        }
    }
    int stick = RuntimeConfigFile::StickAimSpeed();
    if (LyokoMenu::Slider(Tr("Aim speed, right stick", "Velocidad al apuntar, stick derecho", "Vitesse de visée, stick droit",
                             "Velocità di mira, levetta destra"),
                          &stick, 1, 5, 1, "",
                          Tr("Press the right stick to bring the pointer back to the centre.", "Pulsa el stick derecho para centrar el puntero.",
                             "Appuyez sur le stick droit pour recentrer le pointeur.", "Premi la levetta destra per riportare il puntatore al centro."))) {
        RuntimeConfigFile::SetStickAimSpeed(stick);
    }

    LyokoMenu::Section(Tr("GESTURES", "GESTOS", "GESTES", "GESTI"));
    bool autoWallJump = RuntimeConfigFile::AutoWallJump();
    if (LyokoMenu::Toggle(Tr("Auto wall-jump (Odd)", "Salto entre paredes automático (Odd)",
                             "Saut mural automatique (Odd)", "Salto tra pareti automatico (Odd)"),
                          &autoWallJump,
                          Tr("Hold Power (C), Jump or Swing to climb wall to wall automatically. Off, hold Jump and swing sideways on each wall.",
                             "Mantén Poder (C), Saltar o Sacudir para escalar pared a pared automáticamente. Apagado, mantén Saltar y sacude a los lados en cada pared.",
                             "Maintenez Pouvoir (C), Sauter ou Secouer pour grimper automatiquement de mur en mur. Désactivé, maintenez Sauter et secouez sur les côtés à chaque mur.",
                             "Tieni premuto Potere (C), Salta o Scuoti per arrampicarti automaticamente da una parete all'altra. Disattivato, tieni premuto Salta e scuoti di lato su ogni parete."))) {
        RuntimeConfigFile::SetAutoWallJump(autoWallJump);
    }
    if (assigned >= 0) {
        LyokoMenu::Section(Tr("GAMEPAD BUTTONS", "BOTONES DEL MANDO", "BOUTONS DE LA MANETTE", "PULSANTI DEL CONTROLLER"));
        uint32_t count = 0, altCount = 0;
        const PADButtonMapping* mappings = PADGetButtonMappings(0, &count);
        const PADButtonMapping* second = PADGetAltButtonMappings(0, &altCount);
        const auto nativeFor = [](const PADButtonMapping* list, uint32_t size, uint16_t button) {
            for (uint32_t i = 0; list != nullptr && i < size; ++i) {
                if (list[i].padButton == button) return list[i].nativeButton;
            }
            return static_cast<uint32_t>(PAD_NATIVE_BUTTON_INVALID);
        };
        for (size_t i = 0; i < kControllerButtons.size(); ++i) {
            std::string label = actions[kPadActions[i]];
            if (i == 7) label += " (2)";
            std::string value = PadButtonName(nativeFor(mappings, count, kControllerButtons[i].padButton));
            if (const uint32_t alt = nativeFor(second, altCount, kControllerButtons[i].padButton); alt != PAD_NATIVE_BUTTON_INVALID) {
                value += std::string("  /  ") + PadButtonName(alt);
            }
            if (LyokoMenu::Button(label.c_str(), value.c_str(), bindHelp)) {
                StartCapture(true, i, actions[kPadActions[i]]);
            }
        }
        if (LyokoMenu::Button(Tr("Default buttons", "Botones por defecto", "Boutons par défaut", "Pulsanti predefiniti"), "", "")) {
            PADRestoreDefaultMapping(0);
            uint32_t restoredCount = 0;
            const PADButtonMapping* restored = PADGetButtonMappings(0, &restoredCount);
            for (size_t i = 0; i < kControllerButtons.size(); ++i) {
                PADSetAltButtonMapping(0, PADButtonMapping{PAD_NATIVE_BUTTON_INVALID, kControllerButtons[i].padButton});
                RuntimeConfigFile::SetPortControllerButton(
                    0, i, NativeBindingConfig(nativeFor(restored, restoredCount, kControllerButtons[i].padButton)));
            }
            PADSerializeMappings();
        }
    }

    LyokoMenu::Section(Tr("KEYBOARD AND MOUSE", "TECLADO Y RATÓN", "CLAVIER ET SOURIS", "TASTIERA E MOUSE"));
    for (size_t i = 0; i < Count; ++i) {
        const auto action = static_cast<Action>(i);
        const std::string value = KeyLabel(action);
        if (LyokoMenu::Button(actions[i], value.c_str(), bindHelp)) {
            StartCapture(false, i, actions[i]);
        }
    }
    if (LyokoMenu::Button(Tr("Default keys", "Teclas por defecto", "Touches par défaut", "Tasti predefiniti"), "", "")) {
        ResetAll();
    }

    LyokoMenu::Section(Tr("MORE", "MÁS", "PLUS", "ALTRO"));
    if (LyokoMenu::Button(Tr("Wii Remotes and advanced options", "Mandos de Wii y opciones avanzadas", "Télécommandes Wii et options avancées",
                             "Telecomandi Wii e opzioni avanzate"),
                          "", Tr("Opens a separate window, in English and for the mouse.", "Abre una ventana aparte, en inglés y para el ratón.",
                                 "Ouvre une fenêtre à part, en anglais et pour la souris.", "Apre una finestra a parte, in inglese e per il mouse."))) {
        g_classicSettings = true;
    }
}

void SoundPage() {
    const auto volume = [](const char* label, int* percent, const char* help, auto apply) {
        if (LyokoMenu::Slider(label, percent, 0, 100, 5, " %", help)) {
            apply(static_cast<float>(*percent) / 100.0f);
        }
    };
    volume(Tr("Volume", "Volumen", "Volume", "Volume"), &g_audioVolumePercent, "", [](float value) {
        AudioBackend::Instance().SetMasterVolume(value);
        RuntimeConfigFile::SetAudioVolume(value);
    });
    volume(Tr("Music", "Música", "Musique", "Musica"), &g_musicVolumePercent, "", [](float value) {
        MusicAttenuation::SetMusicVolume(value);
        RuntimeConfigFile::SetMusicVolume(value);
    });
    if (LyokoMenu::Toggle(Tr("Mute", "Silenciar", "Couper le son", "Disattiva audio"), &g_audioMuted, "")) {
        AudioBackend::Instance().SetMuted(g_audioMuted);
        RuntimeConfigFile::SetAudioMuted(g_audioMuted);
    }
    if (LyokoMenu::Toggle(Tr("Silence the music with other players", "Quitar la música si suena otro reproductor",
                             "Couper la musique si un autre lecteur joue", "Togli la musica se suona un altro lettore"),
                          &g_attenuateMusicWhenMediaPlays,
                          Tr("The game's music stops while Spotify, a browser or another player is sounding.",
                             "La música del juego se calla mientras suenan Spotify, el navegador u otro reproductor.",
                             "La musique du jeu se tait quand Spotify, un navigateur ou un autre lecteur joue.",
                             "La musica del gioco tace mentre suonano Spotify, il browser o un altro lettore."))) {
        MusicAttenuation::SetEnabled(g_attenuateMusicWhenMediaPlays);
        RuntimeConfigFile::SetAttenuateMusicWhenMediaPlays(g_attenuateMusicWhenMediaPlays);
    }
}

// What the old settings bar had for real Wii Remotes, several players and Dolphin expressions
void DrawClassicSettings() {
    if (!g_classicSettings) {
        return;
    }
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(560.0f, size.y * 0.8f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Controllers", &g_classicSettings, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        DrawControllerSettings();
        DrawRebindPrompt();
        ImGui::Separator();
        DrawKeyBinding("Mute shortcut", g_muteHotkey, RebindKind::MuteHotkey, 0);
        debug_overlay::DrawModMenus();
    }
    ImGui::End();
}

void DrawTexturesNotice() {
    const LyokoTextures::Status status = LyokoTextures::GetStatus();
    if (status.state != LyokoTextures::State::Building || g_topBarVisible || status.total == 0) {
        return;
    }
    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    if (ImGui::Begin("Textures", nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::Text("%s %u%%", Tr("HD textures", "Texturas HD", "Textures HD", "Texture HD"), status.done * 100 / status.total);
    }
    ImGui::End();
}

void DrawMenu() {
    if (LyokoMenu::TakeOpenRequest() && g_f10Menu && !StartupScreenVisible() && !g_capture.active) {
        SetTopBarVisible(!g_topBarVisible);
    }
    // what was pressed for the game must be let go before it means something here
    static bool settling = false;
    const bool capturing = g_capture.active;
    UpdateCapture();
    settling = (settling || (capturing && !g_capture.active)) && LyokoMenu::InputHeld();
    const bool busy = capturing || settling || g_classicSettings;
    if (LyokoMenu::TakeCloseRequest() && !busy) {
        SetTopBarVisible(false);
    }
    if (!g_topBarVisible) {
        g_classicSettings = false;
        g_capture.active = false;
        g_quitAsked = {};
    }
    const std::array<LyokoMenu::Tab, 6> tabs{{
        {Tr("Game", "Juego", "Jeu", "Gioco"), LyokoMenu::Icon::Game},
        {Tr("Picture", "Imagen", "Image", "Immagine"), LyokoMenu::Icon::Picture},
        {Tr("HD textures", "Texturas HD", "Textures HD", "Texture HD"), LyokoMenu::Icon::Texture},
#if defined(_WIN32)
        {Tr("DLSS, FSR and smoothness", "DLSS, FSR y fluidez", "DLSS, FSR et fluidité", "DLSS, FSR e fluidità"), LyokoMenu::Icon::Speed},
#else
        {Tr("Smoothness", "Fluidez", "Fluidité", "Fluidità"), LyokoMenu::Icon::Speed},
#endif
        {Tr("Controls", "Controles", "Commandes", "Comandi"), LyokoMenu::Icon::Pad},
        {Tr("Sound", "Sonido", "Son", "Audio"), LyokoMenu::Icon::Sound},
    }};
    LyokoMenu::SetInteractive(!busy);
    const int page = LyokoMenu::Begin(g_topBarVisible, tabs,
                                      {Tr("Choose", "Elegir", "Choisir", "Scegli"), Tr("Back to the game", "Volver al juego", "Retour au jeu", "Torna al gioco"),
                                       Tr("Section", "Sección", "Section", "Sezione")});
    if (page < 0) {
        return;
    }
    switch (page) {
    case 0: GamePage(); break;
    case 1: PicturePage(); break;
    case 2: TexturesPage(); break;
    case 3: SpeedPage(); break;
    case 4: ControlsPage(); break;
    default: SoundPage(); break;
    }
    LyokoMenu::End();
    if (g_capture.active) {
        const int left = static_cast<int>(std::chrono::duration<float>(g_capture.deadline - Clock::now()).count()) + 1;
        const std::string small = std::string(Tr("Esc: leave it as it is.  Delete: empty.  ", "Esc: dejarlo como está.  Supr: vacío.  ",
                                                 "Échap : ne rien changer.  Suppr : vide.  ", "Esc: lascia com'è.  Canc: vuoto.  ")) +
                                  std::to_string(left);
        LyokoMenu::Prompt(g_capture.pad ? Tr("PRESS A BUTTON OF THE GAMEPAD", "PULSA UN BOTÓN DEL MANDO", "APPUYEZ SUR UN BOUTON DE LA MANETTE",
                                             "PREMI UN PULSANTE DEL CONTROLLER")
                                        : Tr("PRESS A KEY OR A MOUSE BUTTON", "PULSA UNA TECLA O UN BOTÓN DEL RATÓN",
                                             "APPUYEZ SUR UNE TOUCHE OU UN BOUTON DE LA SOURIS", "PREMI UN TASTO O UN PULSANTE DEL MOUSE"),
                          g_capture.label, small.c_str());
    }
    DrawClassicSettings();
}

// LYOKO_MENU=frame: opens the menu there, shows every page to the screenshot script and closes it.
void TestMenu() {
    static const uint64_t from = [] {
        const char* value = std::getenv("LYOKO_MENU");
        return value != nullptr ? std::strtoull(value, nullptr, 10) : UINT64_MAX;
    }();
    static int step = 0;
    if (g_presentedFrame < from || step < 0) {
        return;
    }
    const int page = step / 90;
    if (step == 0) {
        SetTopBarVisible(true);
    }
    if (page >= 7) {
        SetTopBarVisible(false);
        step = -1;
        return;
    }
    if (step % 90 == 0) {
        LyokoMenu::SelectTab(std::min(page, 5) == 5 && page == 6 ? 4 : page);
        LyokoMenu::SelectRow(page == 6 ? 22 : 1);
    }
    if (step % 90 == 30) {
        RT_LOG(RT_TAG_RUNTIME) << "[replay] shot " << 900000 + page << std::endl;
    }
    ++step;
}
