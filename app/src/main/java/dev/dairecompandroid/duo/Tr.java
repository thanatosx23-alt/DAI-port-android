package dev.dairecompandroid.duo;

import java.io.File;
import java.util.HashMap;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The options panel's and launcher's own words in the language the Language row chose
 * (files/language), for Dragon Age II's seven: English as written in the code, Spanish,
 * Italian, French, German, Polish and Russian from the table below. Text the table does
 * not have stays English. A number inside a phrase ("Extracting 40%") is matched as {n}.
 */
final class Tr {

    private static final String[] LANGUAGES = {"es", "it", "fr", "de", "pl", "ru"};

    // English, then es, it, fr, de, pl, ru.
    private static final String[][] TABLE = {
        // Tabs and the panel
        {"Launcher", "Inicio", "Avvio", "Lanceur", "Starter", "Uruchamianie", "Запуск"},
        {"Visual", "Imagen", "Grafica", "Affichage", "Grafik", "Grafika", "Графика"},
        {"Audio", "Sonido", "Audio", "Son", "Ton", "Dźwięk", "Звук"},
        {"Performance", "Rendimiento", "Prestazioni", "Performances", "Leistung", "Wydajność",
            "Производительность"},
        {"Game", "Juego", "Gioco", "Jeu", "Spiel", "Gra", "Игра"},
        {"Options", "Opciones", "Opzioni", "Options", "Optionen", "Opcje", "Настройки"},
        {"The game is paused", "El juego está en pausa", "Il gioco è in pausa",
            "Le jeu est en pause", "Das Spiel ist pausiert", "Gra jest wstrzymana",
            "Игра приостановлена"},
        {"Resume  ✕", "Continuar  ✕", "Riprendi  ✕", "Reprendre  ✕", "Weiter  ✕", "Wznów  ✕",
            "Продолжить  ✕"},
        {"LB RB tab    ↑↓ choose    ←→ change    ", "LB RB pestaña    ↑↓ elegir    ←→ cambiar    ",
            "LB RB scheda    ↑↓ scegli    ←→ cambia    ", "LB RB onglet    ↑↓ choisir    ←→ changer    ",
            "LB RB Reiter    ↑↓ wählen    ←→ ändern    ", "LB RB karta    ↑↓ wybierz    ←→ zmień    ",
            "LB RB вкладка    ↑↓ выбор    ←→ изменить    "},
        {" select    Start launch", " seleccionar    Start iniciar", " seleziona    Start avvia",
            " sélectionner    Start lancer", " auswählen    Start starten", " wybierz    Start uruchom",
            " выбрать    Start запуск"},
        {" change    ", " cambiar    ", " cambia    ", " changer    ", " ändern    ", " zmień    ",
            " изменить    "},
        {" close", " cerrar", " chiudi", " fermer", " schließen", " zamknij", " закрыть"},
        {"By touch: tap a row to choose it, then the left or right of its value",
            "Táctil: toca una fila para elegirla y luego la izquierda o la derecha de su valor",
            "Al tocco: tocca una riga per sceglierla, poi la sinistra o la destra del suo valore",
            "Au toucher : touchez une ligne pour la choisir, puis la gauche ou la droite de sa valeur",
            "Per Touch: Zeile antippen, dann links oder rechts vom Wert tippen",
            "Dotykiem: stuknij wiersz, aby go wybrać, a potem lewą lub prawą stronę wartości",
            "Касанием: нажмите строку, затем левую или правую часть значения"},
        {"* Needs a restart of the game: changed while playing, it applies at the next start",
            "* Requiere reiniciar el juego: si se cambia jugando, se aplica en el próximo inicio",
            "* Richiede il riavvio del gioco: se cambiato in partita, vale dal prossimo avvio",
            "* Nécessite de relancer le jeu : modifié en jeu, il s'applique au prochain lancement",
            "* Erfordert einen Neustart: im Spiel geändert, gilt es ab dem nächsten Start",
            "* Wymaga ponownego uruchomienia gry: zmienione w trakcie gry działa od następnego startu",
            "* Нужен перезапуск игры: изменённое во время игры применится при следующем запуске"},

        // Launcher rows
        {"Launch Dragon Age II", "Iniciar Dragon Age II", "Avvia Dragon Age II",
            "Lancer Dragon Age II", "Dragon Age II starten", "Uruchom Dragon Age II",
            "Запустить Dragon Age II"},
        {"See releases on GitHub", "Ver versiones en GitHub", "Vedi le versioni su GitHub",
            "Voir les versions sur GitHub", "Versionen auf GitHub ansehen",
            "Zobacz wydania na GitHubie", "Выпуски на GitHub"},
        {"Build", "Compilar", "Compila", "Compiler", "Erstellen", "Kompiluj", "Сборка"},
        {"Disc image (.iso)", "Imagen de disco (.iso)", "Immagine disco (.iso)",
            "Image disque (.iso)", "Disc-Image (.iso)", "Obraz płyty (.iso)", "Образ диска (.iso)"},
        {"Downloadable content (Xbox 360 packages)", "Contenido descargable (paquetes de Xbox 360)",
            "Contenuti scaricabili (pacchetti Xbox 360)",
            "Contenu téléchargeable (paquets Xbox 360)",
            "Herunterladbare Inhalte (Xbox-360-Pakete)",
            "Zawartość do pobrania (pakiety Xbox 360)",
            "Загружаемый контент (пакеты Xbox 360)"},
        {"Title update 3 (recommended)", "Actualización 3 (recomendada)",
            "Aggiornamento 3 (consigliato)", "Mise à jour 3 (recommandée)",
            "Titel-Update 3 (empfohlen)", "Aktualizacja 3 (zalecana)", "Обновление 3 (рекомендуется)"},
        {"Lossless Scaling (Lossless.dll)", "Lossless Scaling (Lossless.dll)",
            "Lossless Scaling (Lossless.dll)", "Lossless Scaling (Lossless.dll)",
            "Lossless Scaling (Lossless.dll)", "Lossless Scaling (Lossless.dll)",
            "Lossless Scaling (Lossless.dll)"},
        {"Saves - export, import, delete, restore",
            "Partidas - exportar, importar, borrar, restaurar",
            "Salvataggi - esporta, importa, elimina, ripristina",
            "Sauvegardes - exporter, importer, supprimer, restaurer",
            "Spielstände - exportieren, importieren, löschen, wiederherstellen",
            "Zapisy - eksport, import, usuwanie, przywracanie",
            "Сохранения - экспорт, импорт, удаление, восстановление"},
        {"Close", "Cerrar", "Chiudi", "Fermer", "Schließen", "Zamknij", "Закрыть"},
        {"Quit the game", "Salir del juego", "Esci dal gioco", "Quitter le jeu", "Spiel beenden",
            "Wyjdź z gry", "Выйти из игры"},
        {"Photo mode", "Modo foto", "Modalità foto", "Mode photo", "Fotomodus", "Tryb zdjęć",
            "Фоторежим"},
        {"Export logs", "Exportar registros", "Esporta i log", "Exporter les journaux",
            "Protokolle exportieren", "Eksportuj logi", "Экспорт журналов"},
        {"Exit and export save/logs", "Salir y exportar partida/registros",
            "Esci ed esporta salvataggio/log", "Quitter et exporter sauvegarde/journaux",
            "Beenden und Spielstand/Protokolle exportieren", "Wyjdź i eksportuj zapis/logi",
            "Выйти и экспортировать сохранение/журналы"},
        {"About and licences", "Acerca de y licencias", "Informazioni e licenze",
            "À propos et licences", "Info und Lizenzen", "O aplikacji i licencje",
            "О программе и лицензии"},

        // Launcher values and status
        {"Choose…", "Elegir…", "Scegli…", "Choisir…", "Wählen…", "Wybierz…", "Выбрать…"},
        {"Choose?", "Elegir…", "Scegli…", "Choisir…", "Wählen…", "Wybierz…", "Выбрать…"},
        {"Reading…", "Leyendo…", "Lettura…", "Lecture…", "Wird gelesen…", "Odczyt…", "Чтение…"},
        {"Extracting {n}%", "Extrayendo {n}%", "Estrazione {n}%", "Extraction {n}%",
            "Entpacken {n}%", "Rozpakowywanie {n}%", "Распаковка {n}%"},
        {"Extracted", "Extraída", "Estratta", "Extraite", "Entpackt", "Rozpakowany", "Распакован"},
        {"Not finished", "Sin terminar", "Non finito", "Inachevé", "Nicht fertig", "Nieukończony",
            "Не завершено"},
        {"In place", "Instalada", "Presente", "En place", "Vorhanden", "Na miejscu", "На месте"},
        {"Not usable", "No válida", "Non utilizzabile", "Inutilisable", "Nicht verwendbar",
            "Nieużywalna", "Непригодно"},
        {"Installing {n}%", "Instalando {n}%", "Installazione {n}%", "Installation {n}%",
            "Installieren {n}%", "Instalowanie {n}%", "Установка {n}%"},
        {"{n} installed", "{n} instalados", "{n} installati", "{n} installés", "{n} installiert",
            "Zainstalowano: {n}", "Установлено: {n}"},
        {"building {n}%", "compilando {n}%", "compilazione {n}%", "compilation {n}%",
            "erstellen {n}%", "kompilacja {n}%", "сборка {n}%"},
        {"Done", "Hecho", "Fatto", "Terminé", "Fertig", "Gotowe", "Готово"},
        {"not yet", "aún no", "non ancora", "pas encore", "noch nicht", "jeszcze nie", "ещё нет"},
        {"failed", "falló", "non riuscita", "échec", "fehlgeschlagen", "nieudana", "ошибка"},
        {"Build again", "Compilar de nuevo", "Compila di nuovo", "Recompiler", "Neu erstellen",
            "Kompiluj ponownie", "Собрать заново"},
        {"Start", "Empezar", "Inizia", "Démarrer", "Starten", "Rozpocznij", "Начать"},
        {"Ready", "Listo", "Pronto", "Prêt", "Bereit", "Gotowe", "Готово"},
        {"Setting up", "Preparando", "Preparazione", "Préparation", "Einrichtung", "Przygotowanie",
            "Подготовка"},
        {"Building the game's code", "Compilando el código del juego",
            "Compilazione del codice del gioco", "Compilation du code du jeu",
            "Spielcode wird erstellt", "Kompilowanie kodu gry", "Сборка кода игры"},
        {"Building failed", "La compilación falló", "Compilazione non riuscita",
            "La compilation a échoué", "Erstellen fehlgeschlagen", "Kompilacja nieudana",
            "Сборка не удалась"},
        {"Ready to build", "Listo para compilar", "Pronto per la compilazione",
            "Prêt à compiler", "Bereit zum Erstellen", "Gotowe do kompilacji", "Готово к сборке"},

        // Option titles
        {"Frame rate", "Fotogramas por segundo", "Frequenza fotogrammi", "Fréquence d'images",
            "Bildrate", "Liczba klatek", "Частота кадров"},
        {"Upscaling", "Escalado", "Upscaling", "Mise à l'échelle", "Hochskalierung", "Skalowanie",
            "Масштабирование"},
        {"Aspect ratio", "Relación de aspecto", "Proporzioni", "Format d'image", "Seitenverhältnis",
            "Proporcje obrazu", "Соотношение сторон"},
        {"Rendering resolution", "Resolución de renderizado", "Risoluzione di rendering",
            "Résolution de rendu", "Renderauflösung", "Rozdzielczość renderowania",
            "Разрешение рендеринга"},
        {"Field of view", "Campo de visión", "Campo visivo", "Champ de vision", "Sichtfeld",
            "Pole widzenia", "Поле зрения"},
        {"Field of view in conversations", "Campo de visión en conversaciones",
            "Campo visivo nei dialoghi", "Champ de vision en dialogue", "Sichtfeld in Gesprächen",
            "Pole widzenia w rozmowach", "Поле зрения в диалогах"},
        {"Motion blur", "Desenfoque de movimiento", "Sfocatura di movimento", "Flou de mouvement",
            "Bewegungsunschärfe", "Rozmycie ruchu", "Размытие движения"},
        {"Depth of field in conversations", "Profundidad de campo en conversaciones",
            "Profondità di campo nei dialoghi", "Profondeur de champ en dialogue",
            "Tiefenschärfe in Gesprächen", "Głębia ostrości w rozmowach",
            "Глубина резкости в диалогах"},
        {"FSR 3.1 sharpening", "Nitidez de FSR 3.1", "Nitidezza FSR 3.1", "Netteté FSR 3.1",
            "FSR-3.1-Schärfung", "Wyostrzanie FSR 3.1", "Резкость FSR 3.1"},
        {"Frame generation", "Generación de fotogramas", "Generazione di fotogrammi",
            "Génération d'images", "Bildgenerierung", "Generowanie klatek", "Генерация кадров"},
        {"Colour", "Color", "Colore", "Couleur", "Farbe", "Kolor", "Цвет"},
        {"HDR paper white", "Blanco de papel HDR", "Bianco carta HDR", "Blanc papier HDR",
            "HDR-Papierweiß", "Biel papieru HDR", "Белый HDR"},
        {"Dynamic shadows", "Sombras dinámicas", "Ombre dinamiche", "Ombres dynamiques",
            "Dynamische Schatten", "Dynamiczne cienie", "Динамические тени"},
        {"Post-processing", "Posprocesado", "Post-elaborazione", "Post-traitement",
            "Nachbearbeitung", "Przetwarzanie końcowe", "Постобработка"},
        {"Corner vignette", "Viñeta en las esquinas", "Vignettatura agli angoli",
            "Vignettage des coins", "Eckenvignette", "Winieta w rogach", "Виньетка по углам"},
        {"Shader math", "Cálculo de shaders", "Calcolo degli shader", "Calcul des shaders",
            "Shader-Berechnung", "Obliczenia shaderów", "Вычисления шейдеров"},
        {"Eco shading", "Sombreado eco", "Shading eco", "Ombrage éco", "Eco-Shading",
            "Cieniowanie eko", "Эко-затенение"},
        {"Texture filtering", "Filtrado de texturas", "Filtro delle texture",
            "Filtrage des textures", "Texturfilterung", "Filtrowanie tekstur", "Фильтрация текстур"},
        {"Experimental", "Experimental", "Sperimentale", "Expérimental", "Experimentell",
            "Eksperymentalne", "Экспериментальное"},
        {"Vulkan driver", "Controlador Vulkan", "Driver Vulkan", "Pilote Vulkan", "Vulkan-Treiber",
            "Sterownik Vulkan", "Драйвер Vulkan"},
        {"Import a driver package", "Importar un paquete de controlador",
            "Importa un pacchetto driver", "Importer un pilote", "Treiberpaket importieren",
            "Importuj pakiet sterownika", "Импортировать драйвер"},
        {"Remove the chosen driver", "Quitar el controlador elegido", "Rimuovi il driver scelto",
            "Supprimer le pilote choisi", "Gewählten Treiber entfernen",
            "Usuń wybrany sterownik", "Удалить выбранный драйвер"},
        {"Button prompts", "Iconos de botones", "Icone dei pulsanti", "Icônes des boutons",
            "Tastensymbole", "Ikony przycisków", "Значки кнопок"},
        {"Intro logos", "Logotipos iniciales", "Loghi iniziali", "Logos d'introduction",
            "Intro-Logos", "Logo na starcie", "Вступительные логотипы"},
        {"Autosave when put away", "Autoguardado al salir de la app",
            "Salvataggio automatico in background", "Sauvegarde auto en arrière-plan",
            "Autospeichern im Hintergrund", "Autozapis w tle", "Автосохранение при сворачивании"},
        {"Heat guard", "Control de temperatura", "Controllo temperatura", "Protection thermique",
            "Hitzeschutz", "Ochrona przed przegrzaniem", "Защита от перегрева"},
        {"Lower the frame rate when hot", "Bajar los FPS con calor",
            "Riduci i fotogrammi quando è caldo", "Baisser les images/s à chaud",
            "Bildrate bei Hitze senken", "Obniż klatki przy przegrzaniu",
            "Снижать частоту кадров при нагреве"},
        {"Rest the CPU in the game's waits", "Descansar la CPU en las esperas del juego",
            "Riposa la CPU nelle attese del gioco", "Reposer le CPU pendant les attentes du jeu",
            "CPU in Wartezeiten des Spiels schonen", "Odciążaj CPU w oczekiwaniach gry",
            "Разгружать CPU во время ожиданий игры"},
        {"Rest the CPU while the GPU draws", "Descansar la CPU mientras dibuja la GPU",
            "Riposa la CPU mentre la GPU disegna", "Reposer le CPU pendant le rendu GPU",
            "CPU schonen, während die GPU zeichnet", "Odciążaj CPU, gdy GPU rysuje",
            "Разгружать CPU, пока рисует GPU"},
        {"Headphones", "Auriculares", "Cuffie", "Casque", "Kopfhörer", "Słuchawki", "Наушники"},
        {"Volume boost", "Aumento de volumen", "Aumento del volume", "Amplification du volume",
            "Lautstärkeverstärkung", "Wzmocnienie głośności", "Усиление громкости"},
        {"Second screen", "Segunda pantalla", "Secondo schermo", "Second écran",
            "Zweiter Bildschirm", "Drugi ekran", "Второй экран"},
        {"Performance tab/overlay", "Pestaña/superposición de rendimiento",
            "Scheda/overlay prestazioni", "Onglet/superposition des performances",
            "Leistungs-Reiter/Overlay", "Karta/nakładka wydajności",
            "Вкладка/оверлей производительности"},
        {"Debugging Mode", "Modo de depuración", "Modalità debug", "Mode débogage", "Debug-Modus",
            "Tryb debugowania", "Режим отладки"},
        {"On-screen controller", "Mando en pantalla", "Controller su schermo",
            "Manette à l'écran", "Bildschirm-Controller", "Kontroler ekranowy",
            "Экранный геймпад"},
        {"On-screen controller size", "Tamaño del mando en pantalla",
            "Dimensione del controller su schermo", "Taille de la manette à l'écran",
            "Größe des Bildschirm-Controllers", "Rozmiar kontrolera ekranowego",
            "Размер экранного геймпада"},
        {"Adjust on-screen controls layout", "Ajustar los controles en pantalla",
            "Regola la disposizione dei controlli", "Ajuster la disposition des commandes",
            "Bildschirmsteuerung anordnen", "Dostosuj układ sterowania",
            "Настроить расположение элементов"},
        {"Language", "Idioma", "Lingua", "Langue", "Sprache", "Język", "Язык"},

        // Option values
        {"Bilinear", "Bilineal", "Bilineare", "Bilinéaire", "Bilinear", "Dwuliniowe",
            "Билинейное"},
        {"4:3 (experimental)", "4:3 (experimental)", "4:3 (sperimentale)", "4:3 (expérimental)",
            "4:3 (experimentell)", "4:3 (eksperymentalne)", "4:3 (экспериментально)"},
        {"Off", "No", "No", "Non", "Aus", "Wył.", "Выкл."},
        {"On", "Sí", "Sì", "Oui", "An", "Wł.", "Вкл."},
        {"Quality", "Calidad", "Qualità", "Qualité", "Qualität", "Jakość", "Качество"},
        {"Balanced", "Equilibrado", "Bilanciato", "Équilibré", "Ausgewogen", "Zrównoważony",
            "Баланс"},
        {"Performance", "Rendimiento", "Prestazioni", "Performances", "Leistung", "Wydajność",
            "Производительность"},
        {"Ultra performance", "Ultrarrendimiento", "Ultra prestazioni", "Ultra performances",
            "Ultra-Leistung", "Ultra wydajność", "Ультра производительность"},
        {"Low", "Bajo", "Basso", "Faible", "Niedrig", "Niski", "Низко"},
        {"High", "Alto", "Alto", "Élevé", "Hoch", "Wysoki", "Высоко"},
        {"Accurate", "Fiel", "Fedele", "Fidèle", "Originalgetreu", "Wierny", "Точный"},
        {"Vivid", "Vivo", "Vivido", "Vif", "Lebendig", "Żywy", "Яркий"},
        {"Exact", "Exacto", "Esatto", "Exact", "Exakt", "Dokładny", "Точно"},
        {"Fast", "Rápido", "Veloce", "Rapide", "Schnell", "Szybki", "Быстро"},
        {"Light", "Ligero", "Leggero", "Léger", "Leicht", "Lekki", "Слабо"},
        {"Strong", "Fuerte", "Forte", "Fort", "Stark", "Mocny", "Сильно"},
        {"The game's own", "El del juego", "Quello del gioco", "Celui du jeu", "Wie im Spiel",
            "Jak w grze", "Как в игре"},
        {"Show", "Mostrar", "Mostra", "Afficher", "Zeigen", "Pokaż", "Показать"},
        {"Hide", "Ocultar", "Nascondi", "Masquer", "Ausblenden", "Ukryj", "Скрыть"},
        {"System", "Del sistema", "Di sistema", "Système", "System", "Systemowy", "Системный"},
        {"Remove", "Quitar", "Rimuovi", "Supprimer", "Entfernen", "Usuń", "Удалить"},
        {"Shown", "Mostrados", "Mostrati", "Affichés", "Gezeigt", "Pokazywane", "Показывать"},
        {"Skipped", "Omitidos", "Saltati", "Passés", "Übersprungen", "Pomijane", "Пропускать"},
        {"Stereo", "Estéreo", "Stereo", "Stéréo", "Stereo", "Stereo", "Стерео"},
        {"Surround", "Envolvente", "Surround", "Surround", "Surround", "Przestrzenny",
            "Объёмный"},
        {"Companion deck", "Panel del grupo", "Pannello del gruppo", "Panneau du groupe",
            "Gruppen-Übersicht", "Panel drużyny", "Панель отряда"},
        {"Adjust", "Ajustar", "Regola", "Ajuster", "Anpassen", "Dostosuj", "Настроить"},
        {"91? (the game's)", "91° (el del juego)", "91° (quello del gioco)", "91° (celui du jeu)",
            "91° (wie im Spiel)", "91° (jak w grze)", "91° (как в игре)"},
        {"91° (the game's)", "91° (el del juego)", "91° (quello del gioco)", "91° (celui du jeu)",
            "91° (wie im Spiel)", "91° (jak w grze)", "91° (как в игре)"},
    };

    private static final Pattern NUMBER = Pattern.compile("\\d[\\d,.]*");

    private static String language = "en";
    private static Map<String, String> words = new HashMap<>();

    private Tr() {
    }

    /** Takes the Language row's choice (files/language); English when it is none of ours. */
    static void load(File filesDir) {
        String chosen = Options.read(filesDir, Options.byFile("language"));
        if (chosen.equals(language)) {
            return;
        }
        language = chosen;
        Map<String, String> table = new HashMap<>();
        int column = -1;
        for (int i = 0; i < LANGUAGES.length; i++) {
            if (LANGUAGES[i].equals(chosen)) {
                column = i + 1;
            }
        }
        if (column > 0) {
            for (String[] row : TABLE) {
                table.put(row[0], row[column]);
            }
        }
        words = table;
    }

    /** The text in the chosen language, or as given when the table has no such phrase. */
    static String t(String english) {
        if (english == null || english.isEmpty() || words.isEmpty()) {
            return english;
        }
        String direct = words.get(english);
        if (direct != null) {
            return direct;
        }
        Matcher number = NUMBER.matcher(english);
        if (number.find()) {
            String key = english.substring(0, number.start()) + "{n}"
                    + english.substring(number.end());
            String found = words.get(key);
            if (found != null) {
                return found.replace("{n}", number.group());
            }
        }
        return english;
    }
}
