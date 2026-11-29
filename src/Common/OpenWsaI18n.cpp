#include "OpenWsaI18n.h"
#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace openwsa::i18n
{
    namespace
    {
        constexpr const wchar_t* kRegPath = L"Software\\Microsoft\\WSA";
        constexpr const wchar_t* kRegValue = L"UiLanguage";

        struct Entry
        {
            const wchar_t* text[static_cast<int>(Lang::Count)];
        };

        // Complete 8-language table: { zh-CN, zh-TW, en-US, ja-JP, ko-KR, de-DE, fr-FR, es-ES }
        static constexpr Entry kEntries[] = {
            { { L"开", L"開", L"On", L"オン", L"켬", L"Ein", L"Activé", L"Activado" } },
            { { L"关", L"關", L"Off", L"オフ", L"끔", L"Aus", L"Désactivé", L"Desactivado" } },
            { { L"关闭", L"關閉", L"Turn off", L"オフにする", L"끄기", L"Ausschalten", L"Désactiver", L"Desactivar" } },
            { { L"取消", L"取消", L"Cancel", L"キャンセル", L"취소", L"Abbrechen", L"Annuler", L"Cancelar" } },
            { { L"重置", L"重設", L"Reset", L"リセット", L"초기화", L"Zurücksetzen", L"Réinitialiser", L"Restablecer" } },
            { { L"打开", L"開啟", L"Open", L"開く", L"열기", L"Öffnen", L"Ouvrir", L"Abrir" } },
            { { L"无", L"無", L"None", L"なし", L"없음", L"Keine", L"Aucun", L"Ninguno" } },
            { { L"系统默认", L"系統預設", L"System default", L"システム既定", L"시스템 기본값", L"Systemstandard", L"Par défaut", L"Predeterminado del sistema" } },
            { { L"自定义", L"自訂", L"Custom", L"カスタム", L"사용자 지정", L"Benutzerdefiniert", L"Personnalisé", L"Personalizado" } },
            { { L"输入数值", L"輸入數值", L"Enter value", L"数値を入力", L"값 입력", L"Wert eingeben", L"Saisir une valeur", L"Introducir valor" } },
            { { L"：", L"：", L": ", L"：", L": ", L": ", L" : ", L": " } },
            { { L"）", L"）", L")", L"）", L")", L")", L")", L")" } },
            { { L"显示语言", L"顯示語言", L"Display language", L"表示言語", L"표시 언어", L"Anzeigesprache", L"Langue d'affichage", L"Idioma de visualización" } },
            { { L"选择 OpenWsa 设置与启动界面的显示语言（切换后将自动重启设置界面）", L"選擇 OpenWsa 設定與啟動介面的顯示語言（切換後將自動重新啟動設定介面）", L"Choose the display language for OpenWsa Settings and startup UI (restarts Settings automatically)", L"OpenWsa 設定と起動画面の表示言語を選択します（変更すると設定画面が自動的に再起動します）", L"OpenWsa 설정 및 시작 화면의 표시 언어를 선택합니다(변경 시 설정 창이 자동으로 다시 시작됩니다)", L"Anzeigesprache für OpenWsa-Einstellungen und Startoberfläche wählen (Einstellungen werden automatisch neu gestartet)", L"Choisissez la langue d'affichage des paramètres et du démarrage d'OpenWsa (redémarre automatiquement les paramètres)", L"Elige el idioma de la interfaz de configuración e inicio de OpenWsa (reinicia Configuración automáticamente)" } },
            { { L"跟随 Windows 系统", L"跟隨 Windows 系統", L"Follow Windows", L"Windows の設定に従う", L"Windows 설정 따름", L"Windows folgen", L"Suivre Windows", L"Seguir a Windows" } },
            { { L"选择 OpenWsa 界面显示语言（支持多语言与跟随系统）", L"選擇 OpenWsa 介面顯示語言（支援多語言與跟隨系統）", L"Choose OpenWsa UI display language (multi-language & follow system)", L"OpenWsa UI の表示言語を選択（多言語・システム連動対応）", L"OpenWsa UI 표시 언어 선택(다국어 및 시스템 설정 따름)", L"OpenWsa-Benutzeroberflächensprache wählen (Mehrsprachig & System)", L"Choisir la langue d'OpenWsa (multilingue et langue du système)", L"Elegir el idioma de OpenWsa (multilingüe y idioma del sistema)" } },
            { { L"主页", L"主頁", L"Home", L"ホーム", L"홈", L"Startseite", L"Accueil", L"Inicio" } },
            { { L"应用", L"應用程式", L"Apps", L"アプリ", L"앱", L"Apps", L"Applications", L"Aplicaciones" } },
            { { L"组件", L"小工具", L"Widget", L"ウィジェット", L"위젯", L"Widget", L"Widget", L"Widget" } },
            { { L"系统", L"系統", L"System", L"システム", L"시스템", L"System", L"Système", L"Sistema" } },
            { { L"高级设置", L"進階設定", L"Advanced settings", L"詳細設定", L"고급 설정", L"Erweiterte Einstellungen", L"Paramètres avancés", L"Configuración avanzada" } },
            { { L"关于", L"關於", L"About", L"バージョン情報", L"정보", L"Info", L"À propos", L"Acerca de" } },
            { { L"未找到匹配的应用或功能", L"找不到相符的應用程式或功能", L"No matching apps or settings found", L"一致するアプリまたは設定が見つかりません", L"일치하는 앱 또는 설정을 찾을 수 없습니다", L"Keine passenden Apps oder Einstellungen gefunden", L"Aucune application ou paramètre correspondant", L"No se encontraron aplicaciones ni ajustes coincidentes" } },
            { { L"悬浮球", L"懸浮球", L"Floating orb", L"フローティングボール", L"플로팅 볼", L"Schwebekugel", L"Bulle flottante", L"Esfera flotante" } },
            { { L"应用框", L"應用框", L"App box", L"アプリボックス", L"앱 박스", L"App-Box", L"Boîte d'apps", L"Caja de apps" } },
            { { L"打开 OpenWsa", L"開啟 OpenWsa", L"Open OpenWsa", L"OpenWsa を開く", L"OpenWsa 열기", L"OpenWsa öffnen", L"Ouvrir OpenWsa", L"Abrir OpenWsa" } },
            { { L"显示 / 隐藏桌面小组件", L"顯示 / 隱藏桌面小工具", L"Show / Hide Desktop Widget", L"デスクトップ ウィジェットの表示 / 非表示", L"바탕 화면 위젯 표시 / 숨기기", L"Desktop-Widget anzeigen / ausblenden", L"Afficher / Masquer le widget de bureau", L"Mostrar / Ocultar widget de escritorio" } },
            { { L"退出 OpenWsa", L"結束 OpenWsa", L"Exit OpenWsa", L"OpenWsa を終了", L"OpenWsa 종료", L"OpenWsa beenden", L"Quitter OpenWsa", L"Salir de OpenWsa" } },
            { { L"动态(自动选择)", L"動態（自動選擇）", L"Dynamic (Auto)", L"動的（自動選択）", L"동적(자동 선택)", L"Dynamisch (Auto)", L"Dynamique (Auto)", L"Dinámico (Automático)" } },
            { { L"按需要", L"依需求", L"As needed", L"必要時", L"필요 시", L"Bei Bedarf", L"Selon les besoins", L"Según sea necesario" } },
            { { L"始终分配", L"持續分配", L"Continuous", L"連続", L"연속", L"Kontinuierlich", L"Continu", L"Continuo" } },
            { { L"部分运行中", L"部分執行中", L"Partially running", L"部分的に実行中", L"부분 실행 중", L"Teilweise ausgeführt", L"Partiellement en cours", L"Ejecución parcial" } },
            { { L"已开启 · ADB 已开启", L"已開啟 · ADB 已開啟", L"On · ADB enabled", L"オン · ADB 有効", L"켬 · ADB 사용됨", L"Ein · ADB aktiviert", L"Activé · ADB activé", L"Activado · ADB activado" } },
            { { L"已开启", L"已開啟", L"On", L"オン", L"켬", L"Ein", L"Activé", L"Activado" } },
            { { L"同一专用网络上的设备可以访问 OpenWsa。可以在 127.0.0.1:58526 上连接 ADB。", L"同一私人網路上的裝置可以存取 OpenWsa。可以在 127.0.0.1:58526 上連線 ADB。", L"Devices on the same private network can access OpenWsa. Connect ADB at 127.0.0.1:58526.", L"同じプライベート ネットワーク上のデバイスから OpenWsa にアクセスできます。127.0.0.1:58526 で ADB に接続できます。", L"동일한 개인 네트워크의 장치가 OpenWsa에 액세스할 수 있습니다. 127.0.0.1:58526에서 ADB를 연결할 수 있습니다.", L"Geräte im selben privaten Netzwerk können auf OpenWsa zugreifen. ADB unter 127.0.0.1:58526 verbinden.", L"Les appareils sur le même réseau privé peuvent accéder à OpenWsa. Connectez ADB sur 127.0.0.1:58526.", L"Los dispositivos en la misma red privada pueden acceder a OpenWsa. Conecta ADB en 127.0.0.1:58526." } },
            { { L"同一专用网络上的设备可以访问 OpenWsa。", L"同一私人網路上的裝置可以存取 OpenWsa。", L"Devices on the same private network can access OpenWsa.", L"同じプライベート ネットワーク上のデバイスから OpenWsa にアクセスできます。", L"동일한 개인 네트워크의 장치가 OpenWsa에 액세스할 수 있습니다.", L"Geräte im selben privaten Netzwerk können auf OpenWsa zugreifen.", L"Les appareils sur le même réseau privé peuvent accéder à OpenWsa.", L"Los dispositivos en la misma red privada pueden acceder a OpenWsa." } },
            { { L"已复制 ADB 地址", L"已複製 ADB 位址", L"ADB address copied", L"ADB アドレスをコピーしました", L"ADB 주소 복사됨", L"ADB-Adresse kopiert", L"Adresse ADB copiée", L"Dirección ADB copiada" } },
            { { L"复制 ADB 地址", L"複製 ADB 位址", L"Copy ADB address", L"ADB アドレスをコピー", L"ADB 주소 복사", L"ADB-Adresse kopieren", L"Copier l'adresse ADB", L"Copiar dirección ADB" } },
            { { L"已自动识别当前屏幕桌面网格（2×2 ~ ", L"已自動識別目前螢幕桌面網格（2×2 ~ ", L"Detected desktop grid for this display (2×2 – ", L"現在の画面のデスクトップ グリッドを自動検出しました（2×2 ～ ", L"현재 화면의 바탕 화면 그리드가 자동 감지됨 (2×2 ~ ", L"Desktop-Raster für diesen Bildschirm erkannt (2×2 – ", L"Grille du bureau détectée pour cet écran (2×2 – ", L"Cuadrícula de escritorio detectada para esta pantalla (2×2 – " } },
            { { L"），也可直接拖拽应用框边框逐格缩放", L"），也可直接拖曳應用框邊框逐格縮放", L"); you can also drag the app box edges to resize by grid cell", L"）。アプリボックスの枠をドラッグして1マス単位でサイズ変更もできます", L"). 앱 박스 테두리를 드래그해 칸 단위로 크기를 조절할 수도 있습니다", L"); Sie können auch den Rand der App-Box zellenweise ziehen", L") ; vous pouvez aussi faire glisser les bords de la boîte par cellule", L"); también puedes arrastrar los bordes de la caja celda a celda" } },
            { { L" 列", L" 欄", L" cols", L" 列", L" 열", L" Spalten", L" col.", L" col." } },
            { { L" 行", L" 列", L" rows", L" 行", L" 행", L" Zeilen", L" lign.", L" filas" } },
            { { L"确认重置外部设置？", L"確認重設外部設定？", L"Reset external settings?", L"外部設定をリセットしますか？", L"외부 설정을 초기화하시겠습니까?", L"Externe Einstellungen zurücksetzen?", L"Réinitialiser les paramètres externes ?", L"¿Restablecer la configuración externa?" } },
            { { L"将把所有 Windows 端外部配置恢复为默认状态：", L"將把所有 Windows 端外部設定恢復為預設狀態：", L"This will restore all Windows host settings to defaults:", L"Windows 側のすべての外部設定を既定値に戻します：", L"모든 Windows 호스트 외부 설정이 기본값으로 복원됩니다:", L"Alle externen Windows-Host-Einstellungen werden auf Standard zurückgesetzt:", L"Tous les paramètres hôtes Windows seront réinitialisés par défaut :", L"Se restaurarán todos los ajustes externos de Windows a sus valores predeterminados:" } },
            { { L"• 清除所有应用已记住的窗口弹出大小与位置", L"• 清除所有應用程式已記住的視窗彈出大小與位置", L"• Clear remembered window sizes and positions for all apps", L"• すべてのアプリの記憶済みウィンドウ サイズと位置を消去", L"• 모든 앱의 저장된 창 크기 및 위치 지우기", L"• Gespeicherte Fenstergrößen und -positionen aller Apps löschen", L"• Effacer les tailles et positions mémorisées des fenêtres d'apps", L"• Borrar los tamaños y posiciones de ventana guardados de todas las apps" } },
            { { L"• 解除所有应用标题栏后台保活锁（", L"• 解除所有應用程式標題列背景常駐鎖（", L"• Unlock all titlebar background keep-alive locks (", L"• すべてのアプリのタイトルバー常駐ロックを解除（", L"• 모든 앱의 제목 표시줄 백그라운드 유지 잠금 해제(", L"• Alle Titelleisten-Hintergrundsperren aufheben (", L"• Déverrouiller tous les verrous d'arrière-plan de barre de titre (", L"• Desbloquear todos los bloqueos en segundo plano de la barra de título (" } },
            { { L"• 重置内存、显卡、网络、共享文件夹与开发者模式等宿主机设置", L"• 重設記憶體、顯示卡、網路、共用資料夾與開發人員模式等主機設定", L"• Reset memory, graphics, networking, shared folder, and developer mode settings", L"• メモリ、グラフィック、ネットワーク、共有フォルダー、開発者モードなどのホスト設定をリセット", L"• 메모리, 그래픽, 네트워크, 공유 폴더 및 개발자 모드 등 호스트 설정 초기화", L"• Speicher-, Grafik-, Netzwerk-, Freigabeordner- und Entwicklermodus-Einstellungen zurücksetzen", L"• Réinitialiser mémoire, graphismes, réseau, dossier partagé et mode développeur", L"• Restablecer memoria, gráficos, red, carpeta compartida y modo desarrollador" } },
            { { L"• 重置桌面小组件配置与标签页布局", L"• 重設桌面小工具設定與分頁版面配置", L"• Reset Desktop Widget configuration and tab layout", L"• デスクトップ ウィジェット設定とタブ レイアウトをリセット", L"• 바탕 화면 위젯 구성 및 탭 레이아웃 초기화", L"• Desktop-Widget-Konfiguration und Tab-Layout zurücksetzen", L"• Réinitialiser la configuration du widget et la disposition des onglets", L"• Restablecer la configuración del widget y el diseño de pestañas" } },
            { { L"此操作不会影响安卓系统内部的应用与数据。若虚拟机正在运行，将会先关闭并自动重启设置界面。", L"此操作不會影響 Android 系統內部的應用程式與資料。若虛擬機器正在執行，將會先關閉並自動重新啟動設定介面。", L"Android apps and internal data will not be affected. If the VM is running, it will shut down and Settings will restart.", L"Android 内のアプリやデータには影響しません。VM が実行中の場合は終了し、設定画面が自動的に再起動します。", L"Android 내부 앱과 데이터에는 영향을 주지 않습니다. VM이 실행 중이면 종료 후 설정 화면이 자동으로 다시 시작됩니다.", L"Android-Apps und interne Daten bleiben unberührt. Eine laufende VM wird beendet und die Einstellungen starten neu.", L"Les applications et données Android ne seront pas affectées. Si la VM fonctionne, elle s'arrêtera et les paramètres redémarreront.", L"Las apps y datos internos de Android no se verán afectados. Si la VM está en ejecución, se apagará y Configuración se reiniciará." } },
            { { L"确认重置", L"確認重設", L"Reset now", L"リセットする", L"초기화 확인", L"Jetzt zurücksetzen", L"Réinitialiser", L"Confirmar restablecimiento" } },
            { { L"正在重置...", L"正在重設...", L"Resetting...", L"リセット中...", L"초기화 중...", L"Wird zurückgesetzt...", L"Réinitialisation...", L"Restableciendo..." } },
            { { L"文件", L"檔案", L"Files", L"ファイル", L"파일", L"Dateien", L"Fichiers", L"Archivos" } },
            { { L"打开 OpenWsa 文件文件夹", L"開啟 OpenWsa 檔案資料夾", L"Open OpenWsa Files folder", L"OpenWsa ファイル フォルダーを開く", L"OpenWsa 파일 폴더 열기", L"OpenWsa-Dateiordner öffnen", L"Ouvrir le dossier Fichiers d'OpenWsa", L"Abrir carpeta de archivos de OpenWsa" } },
            { { L"打开 OpenWsa Android 文件管理器", L"開啟 OpenWsa Android 檔案管理員", L"Open OpenWsa Android File Manager", L"OpenWsa Android ファイル マネージャーを開く", L"OpenWsa Android 파일 관리자 열기", L"OpenWsa Android-Dateimanager öffnen", L"Ouvrir le gestionnaire de fichiers Android OpenWsa", L"Abrir el gestor de archivos Android de OpenWsa" } },
            { { L"关闭 OpenWsa", L"關閉 OpenWsa", L"Turn off OpenWsa", L"OpenWsa をオフにする", L"OpenWsa 끄기", L"OpenWsa ausschalten", L"Désactiver OpenWsa", L"Desactivar OpenWsa" } },
            { { L"所有 Android 应用都将关闭，OpenWsa 将在下次打开应用时重新启动", L"所有 Android 應用程式都將關閉，OpenWsa 將在下次開啟應用程式時重新啟動", L"All Android apps will close. OpenWsa will restart the next time you open an app.", L"すべての Android アプリが終了し、次にアプリを開いたときに OpenWsa が再起動されます。", L"모든 Android 앱이 닫히며, 다음에 앱을 열 때 OpenWsa가 다시 시작됩니다.", L"Alle Android-Apps werden geschlossen. OpenWsa startet beim nächsten Öffnen einer App neu.", L"Toutes les applications Android seront fermées. OpenWsa redémarrera à la prochaine ouverture.", L"Se cerrarán todas las aplicaciones Android. OpenWsa se reiniciará la próxima vez que abras una app." } },
            { { L"OpenWsa 已关闭，不再运行", L"OpenWsa 已關閉，不再執行", L"OpenWsa is turned off and no longer running", L"OpenWsa はオフになっており、実行されていません", L"OpenWsa가 꺼져 더 이상 실행되지 않습니다", L"OpenWsa ist ausgeschaltet und wird nicht ausgeführt", L"OpenWsa est désactivé et ne fonctionne plus", L"OpenWsa está desactivado y ya no se está ejecutando" } },
            { { L"停止 Android 子系统虚拟机", L"停止 Android 子系統虛擬機器", L"Stop the Android subsystem virtual machine", L"Android サブシステム仮想マシンを停止", L"Android 하위 시스템 가상 머신 중지", L"Virtuelle Maschine des Android-Subsystems stoppen", L"Arrêter la machine virtuelle du sous-système Android", L"Detener la máquina virtual del subsistema Android" } },
            { { L"重置外部设置", L"重設外部設定", L"Reset external settings", L"外部設定をリセット", L"외부 설정 초기화", L"Externe Einstellungen zurücksetzen", L"Réinitialiser les paramètres externes", L"Restablecer configuración externa" } },
            { { L"重置所有 Windows 端外部配置（含应用窗口大小与位置、标题栏后台锁、桌面小组件、标签顺序及高级选项），不清除安卓内部数据", L"重設所有 Windows 端外部設定（含應用程式視窗大小與位置、標題列背景鎖、桌面小工具、分頁順序及進階選項），不清除 Android 內部資料", L"Reset all Windows host settings (app window bounds, titlebar background locks, Desktop Widget, tab layout, and advanced options) without clearing Android data", L"Windows 側の外部設定（ウィンドウ サイズ・位置、常駐ロック、ウィジェット、タブ配置、詳細オプション）をすべてリセットします（Android 内部データは保持）", L"Android 내부 데이터를 삭제하지 않고 모든 Windows 외부 설정(창 크기/위치, 백그라운드 잠금, 위젯, 탭 레이아웃, 고급 옵션)을 초기화합니다", L"Alle Windows-Host-Einstellungen (Fenstergrößen, Hintergrundsperren, Widget, Tab-Layout, erweiterte Optionen) zurücksetzen, ohne Android-Daten zu löschen", L"Réinitialise tous les paramètres hôtes Windows (tailles de fenêtres, verrous, widget, onglets, options avancées) sans effacer les données Android", L"Restablece todos los ajustes de Windows (tamaño de ventanas, bloqueos, widget, pestañas y opciones avanzadas) sin borrar datos de Android" } },
            { { L"重置所有窗口大小、后台锁与 Windows 端配置", L"重設所有視窗大小、背景鎖與 Windows 端設定", L"Reset all window bounds, background locks, and Windows host settings", L"ウィンドウ サイズ、常駐ロック、Windows 側設定をリセット", L"모든 창 크기, 백그라운드 잠금 및 Windows 호스트 설정 초기화", L"Fenstergrößen, Hintergrundsperren und Windows-Einstellungen zurücksetzen", L"Réinitialiser les fenêtres, verrous et paramètres Windows", L"Restablecer tamaños de ventana, bloqueos y ajustes de Windows" } },
            { { L"桌面小组件", L"桌面小工具", L"Desktop Widget", L"デスクトップ ウィジェット", L"바탕 화면 위젯", L"Desktop-Widget", L"Widget de bureau", L"Widget de escritorio" } },
            { { L"开启桌面小组件", L"開啟桌面小工具", L"Enable Desktop Widget", L"デスクトップ ウィジェットを有効にする", L"바탕 화면 위젯 사용", L"Desktop-Widget aktivieren", L"Activer le widget de bureau", L"Activar widget de escritorio" } },
            { { L"在桌面显示应用框或侧边悬浮球。支持拖入 APK、拖出图标到桌面创建快捷方式及自由排序。", L"在桌面顯示應用框或側邊懸浮球。支援拖入 APK、拖出圖示到桌面建立捷徑及自由排序。", L"Display an app box or floating edge orb on your desktop. Supports APK drag-to-install, desktop shortcuts, and custom ordering.", L"デスクトップにアプリボックスまたはフローティングボールを表示します。APK ドラッグ導入、ショートカット作成、自由な並び替えに対応。", L"바탕 화면에 앱 박스 또는 플로팅 볼을 표시합니다. APK 드래그 설치, 바로 가기 만들기, 자유 정렬을 지원합니다.", L"Zeigt eine App-Box oder Schwebekugel auf dem Desktop an. Unterstützt APK-Drag-and-Drop, Desktop-Verknüpfungen und freie Sortierung.", L"Affiche une boîte d'apps ou une bulle flottante sur le bureau. Prend en charge l'installation d'APK par glisser-déposer et les raccourcis.", L"Muestra una caja de apps o esfera flotante en el escritorio. Admite arrastrar APK para instalar, accesos directos y orden libre." } },
            { { L"在桌面显示应用框或侧边悬浮球", L"在桌面顯示應用框或側邊懸浮球", L"Show app box or floating edge orb on desktop", L"デスクトップにアプリボックスまたはフローティングボールを表示", L"바탕 화면에 앱 박스 또는 플로팅 볼 표시", L"App-Box oder Schwebekugel auf dem Desktop anzeigen", L"Afficher la boîte d'apps ou la bulle sur le bureau", L"Mostrar caja de apps o esfera flotante en el escritorio" } },
            { { L"开机自动启动桌面小组件", L"開機自動啟動桌面小工具", L"Launch Desktop Widget at Windows sign-in", L"Windows 起動時にウィジェットを自動起動", L"Windows 시작 시 바탕 화면 위젯 자동 실행", L"Desktop-Widget beim Windows-Start ausführen", L"Lancer le widget au démarrage de Windows", L"Iniciar widget al iniciar Windows" } },
            { { L"Windows 开机后自动在后台启动桌面小组件（不弹出设置窗口，关闭设置主窗口时自动隐藏到系统托盘）", L"Windows 開機後自動在背景啟動桌面小工具（不彈出設定視窗，關閉設定主視窗時自動隱藏到系統匣）", L"Start Desktop Widget silently in the background when Windows starts (minimizes Settings to system tray when closed)", L"Windows 起動時にバックグラウンドでウィジェットを起動します（設定ウィンドウは開かず、閉じるとトレイに格納）", L"Windows 시작 시 백그라운드에서 위젯을 조용히 실행합니다(설정 창을 닫으면 시스템 트레이로 숨김)", L"Startet das Desktop-Widget beim Windows-Start still im Hintergrund (Einstellungen werden beim Schließen im Infobereich minimiert)", L"Démarre le widget silencieusement en arrière-plan au démarrage de Windows (réduit les paramètres dans la zone de notification)", L"Inicia el widget en segundo plano al iniciar Windows (oculta Configuración en la bandeja del sistema al cerrar)" } },
            { { L"登录 Windows 后静默后台启动小组件", L"登入 Windows 後靜默背景啟動小工具", L"Start widget silently after Windows sign-in", L"Windows サインイン後にバックグラウンド起動", L"Windows 로그인 후 백그라운드에서 자동 실행", L"Widget nach Windows-Anmeldung still starten", L"Démarrer le widget en arrière-plan à la connexion", L"Iniciar widget silenciosamente tras iniciar sesión" } },
            { { L"小组件形态", L"小工具形態", L"Widget style", L"ウィジェット形式", L"위젯 형태", L"Widget-Stil", L"Style du widget", L"Estilo del widget" } },
            { { L"在桌面应用框与侧边悬浮球之间切换", L"在桌面應用框與側邊懸浮球之間切換", L"Switch between Desktop App Box and Floating Edge Orb", L"デスクトップ アプリボックスとフローティングボールを切り替え", L"바탕 화면 앱 박스와 플로팅 볼 간 전환", L"Zwischen Desktop-App-Box und Schwebekugel wechseln", L"Basculer entre boîte d'apps et bulle flottante", L"Cambiar entre caja de apps y esfera flotante" } },
            { { L"桌面应用框", L"桌面應用框", L"Desktop App Box", L"デスクトップ アプリボックス", L"바탕 화면 앱 박스", L"Desktop-App-Box", L"Boîte d'apps de bureau", L"Caja de apps de escritorio" } },
            { { L"侧边悬浮球", L"側邊懸浮球", L"Floating Edge Orb", L"フローティングボール", L"플로팅 볼", L"Schwebekugel", L"Bulle flottante", L"Esfera flotante" } },
            { { L"切换桌面应用框与侧边悬浮球", L"切換桌面應用框與側邊懸浮球", L"Switch Desktop App Box and Floating Edge Orb", L"アプリボックスとフローティングボールを切り替え", L"앱 박스 및 플로팅 볼 전환", L"App-Box und Schwebekugel umschalten", L"Changer entre boîte d'apps et bulle", L"Alternar caja de apps y esfera flotante" } },
            { { L"背景模糊程度", L"背景模糊程度", L"Background blur", L"背景のぼかし強度", L"배경 흐림 강도", L"Hintergrundunschärfe", L"Flou d'arrière-plan", L"Desenfoque de fondo" } },
            { { L"0% 为完全透明，向右滑动从极轻薄雾无级平滑过渡到浓郁磨砂模糊", L"0% 為完全透明，向右滑動從極輕薄霧無段平滑過渡到濃郁霧面模糊", L"0% is fully transparent; slide right for smooth frosted glass blur up to 100%", L"0% で完全透明、右にスライドするとすりガラス状のぼかしを滑らかに強めます", L"0%는 완전 투명이며, 오른쪽으로 밀수록 부드러운 아크릴 흐림 효과가 강해집니다", L"0 % ist völlig transparent; nach rechts ziehen für stufenlose Milchglas-Unschärfe", L"0 % est totalement transparent ; faites glisser vers la droite pour un flou dépoli progressif", L"0% es totalmente transparente; desliza a la derecha para un desenfoque esmerilado suave" } },
            { { L"调节桌面小组件 0%~100% 透明与实时高斯模糊", L"調整桌面小工具 0%~100% 透明與即時高斯模糊", L"Adjust Desktop Widget transparency & live blur (0%–100%)", L"ウィジェットの透明度とリアルタイム ぼかし（0%～100%）を調整", L"위젯 투명도 및 실시간 흐림(0%~100%) 조절", L"Transparenz & Echtzeit-Unschärfe (0 %–100 %) des Widgets anpassen", L"Ajuster la transparence et le flou en temps réel (0 %–100 %)", L"Ajustar transparencia y desenfoque en tiempo real (0%–100%)" } },
            { { L"默认单位格（列 × 行）", L"預設格數（欄 × 列）", L"Default grid size (Cols × Rows)", L"既定のグリッド（列 × 行）", L"기본 그리드(열 × 행)", L"Standardraster (Spalten × Zeilen)", L"Grille par défaut (Col. × Lign.)", L"Cuadrícula predeterminada (Col. × Fil.)" } },
            { { L"自动识别当前屏幕桌面网格，支持从 2×2 到当前屏幕最大行列自由调节", L"自動識別目前螢幕桌面網格，支援從 2×2 到目前螢幕最大行列自由調整", L"Automatically detects your display's desktop grid; adjustable from 2×2 up to screen maximum", L"画面のデスクトップ グリッドを自動認識し、2×2 から画面最大サイズまで自由に調整できます", L"현재 화면의 바탕 화면 그리드를 자동 감지하여 2×2부터 화면 최대치까지 자유롭게 조절할 수 있습니다", L"Erkennt automatisch das Desktop-Raster; frei einstellbar von 2×2 bis zum Bildschirmmaximum", L"Détecte automatiquement la grille de l'écran ; réglable de 2×2 jusqu'au maximum", L"Detecta automáticamente la cuadrícula de la pantalla; ajustable de 2×2 hasta el máximo" } },
            { { L"设置桌面应用框默认列数与行数", L"設定桌面應用框預設欄數與列數", L"Set default columns and rows for Desktop App Box", L"アプリボックスの既定の列数と行数を設定", L"앱 박스의 기본 열 및 행 수 설정", L"Standardspalten und -zeilen der App-Box festlegen", L"Définir les colonnes et lignes par défaut de la boîte", L"Establecer columnas y filas predeterminadas de la caja" } },
            { { L"开发人员模式", L"開發人員模式", L"Developer mode", L"開発者モード", L"개발자 모드", L"Entwicklermodus", L"Mode développeur", L"Modo de desarrollador" } },
            { { L"管理开发人员设置", L"管理開發人員設定", L"Manage developer settings", L"開発者向け設定の管理", L"개발자 설정 관리", L"Entwicklereinstellungen verwalten", L"Gérer les paramètres développeur", L"Administrar opciones de desarrollador" } },
            { { L"开启 ADB 调试", L"開啟 ADB 偵錯", L"Enable ADB debugging", L"ADB デバッグを有効にする", L"ADB 디버깅 사용", L"ADB-Debugging aktivieren", L"Activer le débogage ADB", L"Activar depuración ADB" } },
            { { L"允许通过 ADB 连接 OpenWsa", L"允許透過 ADB 連線 OpenWsa", L"Allow connecting to OpenWsa via ADB", L"ADB 経由で OpenWsa に接続することを許可", L"ADB를 통해 OpenWsa에 연결 허용", L"Verbindung zu OpenWsa über ADB zulassen", L"Autoriser la connexion à OpenWsa via ADB", L"Permitir la conexión a OpenWsa mediante ADB" } },
            { { L"开发人员选项", L"開發人員選項", L"Developer options", L"開発者向けオプション", L"개발자 옵션", L"Entwickleroptionen", L"Options pour les développeurs", L"Opciones de desarrollador" } },
            { { L"折叠项：开发人员模式、管理开发人员设置与 ADB 调试", L"展開項：開發人員模式、管理開發人員設定與 ADB 偵錯", L"Expandable: Developer mode, developer settings, and ADB debugging", L"展開項目：開発者モード、開発者設定管理、ADB デバッグ", L"확장 항목: 개발자 모드, 개발자 설정 관리 및 ADB 디버깅", L"Erweiterbar: Entwicklermodus, Entwicklereinstellungen und ADB-Debugging", L"Dépliable : mode développeur, paramètres et débogage ADB", L"Desplegable: modo desarrollador, ajustes y depuración ADB" } },
            { { L"开发人员选项 > 开启开发人员模式、管理开发人员设置与复制 ADB 地址", L"開發人員選項 > 開啟開發人員模式、管理開發人員設定與複製 ADB 位址", L"Developer options > Enable Developer mode, manage settings & copy ADB address", L"開発者向けオプション > 開発者モード、設定管理、ADB アドレスのコピー", L"개발자 옵션 > 개발자 모드, 개발자 설정 관리 및 ADB 주소 복사", L"Entwickleroptionen > Entwicklermodus, Einstellungen & ADB-Adresse kopieren", L"Options développeur > Mode développeur, paramètres et adresse ADB", L"Opciones de desarrollador > Modo desarrollador, ajustes y copiar dirección ADB" } },
            { { L"开发人员选项 > 允许通过 ADB 连接 OpenWsa (127.0.0.1:58526)", L"開發人員選項 > 允許透過 ADB 連線 OpenWsa (127.0.0.1:58526)", L"Developer options > Allow ADB connections to OpenWsa (127.0.0.1:58526)", L"開発者向けオプション > OpenWsa への ADB 接続を許可 (127.0.0.1:58526)", L"개발자 옵션 > OpenWsa ADB 연결 허용 (127.0.0.1:58526)", L"Entwickleroptionen > ADB-Verbindungen zu OpenWsa zulassen (127.0.0.1:58526)", L"Options développeur > Autoriser les connexions ADB (127.0.0.1:58526)", L"Opciones de desarrollador > Permitir conexiones ADB (127.0.0.1:58526)" } },
            { { L"OpenWsa 资源", L"OpenWsa 資源", L"OpenWsa resources", L"OpenWsa リソース", L"OpenWsa 리소스", L"OpenWsa-Ressourcen", L"Ressources OpenWsa", L"Recursos de OpenWsa" } },
            { { L"OpenWsa 在需要时启动，应用打开较慢", L"OpenWsa 在需要時啟動，應用程式開啟較慢", L"OpenWsa starts when needed; apps take longer to open", L"必要なときに OpenWsa を起動します（アプリの起動に時間がかかります）", L"필요할 때 OpenWsa가 시작되며 앱 실행이 다소 느립니다", L"OpenWsa startet bei Bedarf; Apps öffnen langsamer", L"OpenWsa démarre au besoin ; l'ouverture des apps est plus lente", L"OpenWsa se inicia cuando se necesita; las apps tardan más en abrirse" } },
            { { L"OpenWsa 以最少的资源运行，应用打开速度更快", L"OpenWsa 以最少的資源執行，應用程式開啟速度更快", L"OpenWsa runs with minimal resources; apps open faster", L"最小限のリソースで OpenWsa を維持し、アプリをより速く開きます", L"최소한의 리소스로 OpenWsa를 유지하여 앱이 더 빠르게 열립니다", L"OpenWsa läuft mit minimalen Ressourcen; Apps öffnen schneller", L"OpenWsa fonctionne avec un minimum de ressources ; ouverture plus rapide", L"OpenWsa se ejecuta con recursos mínimos; las apps se abren más rápido" } },
            { { L"OpenWsa 始终在运行并使用电脑资源，应用以最快速度打开", L"OpenWsa 始終在執行並使用電腦資源，應用程式以最快速度開啟", L"OpenWsa is always running using PC resources; apps open fastest", L"OpenWsa を常時実行し、アプリを最速で開きます", L"OpenWsa가 항상 실행되어 앱을 가장 빠르게 엽니다", L"OpenWsa läuft dauerhaft und nutzt PC-Ressourcen; Apps öffnen am schnellsten", L"OpenWsa reste toujours actif ; les apps s'ouvrent le plus rapidement", L"OpenWsa permanece siempre activo; las apps se abren a la máxima velocidad" } },
            { { L"内存分配", L"記憶體分配", L"Memory allocation", L"メモリ割り当て", L"메모리 할당", L"Speicherzuweisung", L"Allocation mémoire", L"Asignación de memoria" } },
            { { L"低(2 GB)", L"低 (2 GB)", L"Low (2 GB)", L"低 (2 GB)", L"낮음(2 GB)", L"Niedrig (2 GB)", L"Faible (2 Go)", L"Bajo (2 GB)" } },
            { { L"默认(", L"預設 (", L"Default (", L"既定 (", L"기본값(", L"Standard (", L"Par défaut (", L"Predeterminado (" } },
            { { L"高(", L"高 (", L"High (", L"高 (", L"높음(", L"Hoch (", L"Élevé (", L"Alto (" } },
            { { L"输入一个介于 2 和 ", L"輸入一個介於 2 與 ", L"Enter a value between 2 and ", L"2 から ", L"2에서 ", L"Wert zwischen 2 und ", L"Saisissez une valeur entre 2 et ", L"Introduce un valor entre 2 y " } },
            { { L" GB 之间的值。内存越大，OpenWsa 性能可能越好。", L" GB 之間的值。記憶體越大，OpenWsa 效能可能越好。", L" GB. More memory can improve OpenWsa performance.", L" GB の間の値を入力してください。メモリが大きいほど OpenWsa の性能が向上します。", L" GB 사이의 값을 입력하세요. 메모리가 클수록 OpenWsa 성능이 향상될 수 있습니다.", L" GB eingeben. Mehr Speicher kann die Leistung von OpenWsa verbessern.", L" Go. Plus de mémoire peut améliorer les performances d'OpenWsa.", L" GB. Más memoria puede mejorar el rendimiento de OpenWsa." } },
            { { L"输入一个介于 2048 和 ", L"輸入一個介於 2048 與 ", L"Enter a value between 2048 and ", L"2048 から ", L"2048에서 ", L"Wert zwischen 2048 und ", L"Saisissez une valeur entre 2048 et ", L"Introduce un valor entre 2048 y " } },
            { { L" MB 之间的值。内存越大，OpenWsa 性能可能越好。", L" MB 之間的值。記憶體越大，OpenWsa 效能可能越好。", L" MB. More memory can improve OpenWsa performance.", L" MB の間の値を入力してください。メモリが大きいほど OpenWsa の性能が向上します。", L" MB 사이의 값을 입력하세요. 메모리가 클수록 OpenWsa 성능이 향상될 수 있습니다.", L" MB eingeben. Mehr Speicher kann die Leistung von OpenWsa verbessern.", L" Mo. Plus de mémoire peut améliorer les performances d'OpenWsa.", L" MB. Más memoria puede mejorar el rendimiento de OpenWsa." } },
            { { L"在重新启动 OpenWsa 之前，更改可能不会生效。", L"在重新啟動 OpenWsa 之前，變更可能不會生效。", L"Changes may not take effect until you restart OpenWsa.", L"OpenWsa を再起動するまで変更は反映されない場合があります。", L"OpenWsa를 다시 시작할 때까지 변경 내용이 적용되지 않을 수 있습니다.", L"Änderungen werden möglicherweise erst nach einem Neustart von OpenWsa wirksam.", L"Les modifications peuvent ne prendre effet qu'après le redémarrage d'OpenWsa.", L"Es posible que los cambios no surtan efecto hasta reiniciar OpenWsa." } },
            { { L"内存和性能", L"記憶體與效能", L"Memory and performance", L"メモリとパフォーマンス", L"메모리 및 성능", L"Arbeitsspeicher und Leistung", L"Mémoire et performances", L"Memoria y rendimiento" } },
            { { L"自定义内存分配数值", L"自訂記憶體分配數值", L"Custom memory allocation value", L"カスタム メモリ割り当て値", L"사용자 지정 메모리 할당 값", L"Benutzerdefinierter Speicherwert", L"Valeur d'allocation mémoire personnalisée", L"Valor personalizado de memoria" } },
            { { L"自定义内存单位", L"自訂記憶體單位", L"Custom memory unit", L"カスタム メモリ単位", L"사용자 지정 메모리 단위", L"Benutzerdefinierte Speichereinheit", L"Unité mémoire personnalisée", L"Unidad personalizada de memoria" } },
            { { L"折叠项：OpenWsa 资源模式与内存分配", L"展開項：OpenWsa 資源模式與記憶體分配", L"Expandable: OpenWsa resource mode and memory allocation", L"展開項目：OpenWsa リソース モードとメモリ割り当て", L"확장 항목: OpenWsa 리소스 모드 및 메모리 할당", L"Erweiterbar: OpenWsa-Ressourcenmodus und Speicherzuweisung", L"Dépliable : mode de ressources et allocation mémoire", L"Desplegable: modo de recursos y asignación de memoria" } },
            { { L"内存和性能 > 按需要 / 部分运行中 / 始终分配", L"記憶體與效能 > 依需求 / 部分執行中 / 持續分配", L"Memory and performance > As needed / Partially running / Continuous", L"メモリとパフォーマンス > 必要時 / 部分的に実行中 / 連続", L"메모리 및 성능 > 필요 시 / 부분 실행 중 / 연속", L"Arbeitsspeicher und Leistung > Bei Bedarf / Teilweise / Kontinuierlich", L"Mémoire et performances > Selon les besoins / Partiel / Continu", L"Memoria y rendimiento > Según necesidad / Parcial / Continuo" } },
            { { L"内存和性能 > 低 / 默认 / 高 / 自定义内存大小", L"記憶體與效能 > 低 / 預設 / 高 / 自訂記憶體大小", L"Memory and performance > Low / Default / High / Custom memory size", L"メモリとパフォーマンス > 低 / 既定 / 高 / カスタム メモリ サイズ", L"메모리 및 성능 > 낮음 / 기본값 / 높음 / 사용자 지정 메모리 크기", L"Arbeitsspeicher und Leistung > Niedrig / Standard / Hoch / Benutzerdefiniert", L"Mémoire et performances > Faible / Défaut / Élevé / Personnalisé", L"Memoria y rendimiento > Bajo / Predeterminado / Alto / Personalizado" } },
            { { L"高性能(默认)", L"高效能 (預設)", L"High performance (Default)", L"高パフォーマンス (既定)", L"고성능(기본값)", L"Hohe Leistung (Standard)", L"Hautes performances (Par défaut)", L"Alto rendimiento (Predeterminado)" } },
            { { L"对所有 Android™ 应用使用高性能 GPU。", L"對所有 Android™ 應用程式使用高效能 GPU。", L"Use the high-performance GPU for all Android™ apps.", L"すべての Android™ アプリに高パフォーマンス GPU を使用します。", L"모든 Android™ 앱에 고성능 GPU를 사용합니다.", L"Hochleistungs-GPU für alle Android™-Apps verwenden.", L"Utiliser le GPU hautes performances pour toutes les apps Android™.", L"Usar la GPU de alto rendimiento para todas las apps Android™." } },
            { { L"节能", L"省電", L"Power saving", L"省電力", L"절전", L"Energiesparen", L"Économie d'énergie", L"Ahorro de energía" } },
            { { L"对所有 Android™ 应用使用节能 GPU。", L"對所有 Android™ 應用程式使用省電 GPU。", L"Use the power-saving GPU for all Android™ apps.", L"すべての Android™ アプリに省電力 GPU を使用します。", L"모든 Android™ 앱에 절전 GPU를 사용합니다.", L"Energiespar-GPU für alle Android™-Apps verwenden.", L"Utiliser le GPU à économie d'énergie pour toutes les apps Android™.", L"Usar la GPU de ahorro de energía para todas las apps Android™." } },
            { { L"特定 GPU", L"特定 GPU", L"Specific GPU", L"特定の GPU", L"특정 GPU", L"Bestimmte GPU", L"GPU spécifique", L"GPU específica" } },
            { { L"选择特定 GPU", L"選擇特定 GPU", L"Select a specific GPU", L"特定の GPU を選択", L"특정 GPU 선택", L"Bestimmte GPU auswählen", L"Sélectionner un GPU spécifique", L"Seleccionar GPU específica" } },
            { { L"图形首选项", L"圖形喜好設定", L"Graphics preference", L"グラフィックス設定", L"그래픽 기본 설정", L"Grafikeinstellung", L"Préférence graphique", L"Preferencia de gráficos" } },
            { { L"折叠项：高性能 GPU、节能 GPU 或特定 GPU", L"展開項：高效能 GPU、省電 GPU 或特定 GPU", L"Expandable: High-performance, power-saving, or specific GPU", L"展開項目：高パフォーマンス GPU、省電力 GPU、または特定の GPU", L"확장 항목: 고성능 GPU, 절전 GPU 또는 특정 GPU", L"Erweiterbar: Hochleistungs-, Energiespar- oder bestimmte GPU", L"Dépliable : GPU hautes performances, économie d'énergie ou spécifique", L"Desplegable: GPU de alto rendimiento, ahorro de energía o específica" } },
            { { L"高性能 GPU（默认）", L"高效能 GPU（預設）", L"High-performance GPU (Default)", L"高パフォーマンス GPU（既定）", L"고성능 GPU(기본값)", L"Hochleistungs-GPU (Standard)", L"GPU hautes performances (Par défaut)", L"GPU de alto rendimiento (Predeterminado)" } },
            { { L"图形首选项 > 对所有 Android 应用使用高性能显卡", L"圖形喜好設定 > 對所有 Android 應用程式使用高效能顯示卡", L"Graphics preference > Use high-performance GPU for all Android apps", L"グラフィックス設定 > すべての Android アプリに高パフォーマンス GPU を使用", L"그래픽 기본 설정 > 모든 Android 앱에 고성능 GPU 사용", L"Grafikeinstellung > Hochleistungs-GPU für alle Android-Apps verwenden", L"Préférence graphique > GPU hautes performances pour toutes les apps", L"Preferencia de gráficos > GPU de alto rendimiento para todas las apps" } },
            { { L"节能 GPU", L"省電 GPU", L"Power-saving GPU", L"省電力 GPU", L"절전 GPU", L"Energiespar-GPU", L"GPU économie d'énergie", L"GPU de ahorro de energía" } },
            { { L"图形首选项 > 对所有 Android 应用使用节能显卡", L"圖形喜好設定 > 對所有 Android 應用程式使用省電顯示卡", L"Graphics preference > Use power-saving GPU for all Android apps", L"グラフィックス設定 > すべての Android アプリに省電力 GPU を使用", L"그래픽 기본 설정 > 모든 Android 앱에 절전 GPU 사용", L"Grafikeinstellung > Energiespar-GPU für alle Android-Apps verwenden", L"Préférence graphique > GPU économie d'énergie pour toutes les apps", L"Preferencia de gráficos > GPU de ahorro de energía para todas las apps" } },
            { { L"图形首选项 > 手动指定运行所用显卡", L"圖形喜好設定 > 手動指定執行所用顯示卡", L"Graphics preference > Choose a specific GPU adapter", L"グラフィックス設定 > 使用する GPU アダプターを手動で指定", L"그래픽 기본 설정 > 사용할 특정 GPU 수동 선택", L"Grafikeinstellung > Bestimmte Grafikkarte manuell auswählen", L"Préférence graphique > Choisir manuellement une carte graphique", L"Preferencia de gráficos > Elegir manualmente una tarjeta gráfica" } },
            { { L"协作(默认)", L"協作 (預設)", L"Cooperative (Default)", L"協調 (既定)", L"협력(기본값)", L"Kooperativ (Standard)", L"Coopératif (Par défaut)", L"Cooperativo (Predeterminado)" } },
            { { L"只有一个 Windows 应用或 Android™ 应用具有窗口焦点。切换到 Windows 应用时，使用的最后一个 Android™ 应用将失去焦点。", L"只有一個 Windows 應用程式或 Android™ 應用程式具有視窗焦點。切換到 Windows 應用程式時，最後使用的 Android™ 應用程式將失去焦點。", L"Only one Windows or Android™ app has focus at a time. Switching to a Windows app unfocuses the active Android™ app.", L"Windows アプリまたは Android™ アプリのいずれか 1 つだけがフォーカスを持ちます。Windows アプリに切り替えると Android™ アプリはフォーカスを失います。", L"한 번에 하나의 Windows 또는 Android™ 앱만 창 포커스를 가집니다. Windows 앱으로 전환하면 마지막 Android™ 앱이 포커스를 잃습니다.", L"Immer nur eine Windows- oder Android™-App hat den Fokus. Beim Wechsel zu einer Windows-App verliert die Android™-App den Fokus.", L"Une seule application Windows ou Android™ a le focus à la fois. Basculer vers Windows retire le focus à l'app Android™.", L"Solo una app de Windows o Android™ tiene el foco a la vez. Al cambiar a Windows, la app Android™ pierde el foco." } },
            { { L"独立", L"獨立", L"Independent", L"独立", L"독립", L"Unabhängig", L"Indépendant", L"Independiente" } },
            { { L"窗口焦点由 Windows 和 OpenWsa 独立维护。这意味着 Android 应用和 Windows 应用可以同时处于焦点。", L"視窗焦點由 Windows 與 OpenWsa 獨立維護。這表示 Android 應用程式與 Windows 應用程式可以同時處於焦點。", L"Window focus is maintained independently by Windows and OpenWsa, allowing Android and Windows apps to stay focused simultaneously.", L"ウィンドウ フォーカスは Windows と OpenWsa で独立して管理され、Android アプリと Windows アプリが同時にフォーカスを保持できます。", L"창 포커스가 Windows와 OpenWsa에서 독립적으로 유지되어 Android 앱과 Windows 앱이 동시에 포커스를 유지할 수 있습니다.", L"Der Fensterfokus wird von Windows und OpenWsa unabhängig verwaltet, sodass Android- und Windows-Apps gleichzeitig aktiv bleiben können.", L"Le focus est géré indépendamment par Windows et OpenWsa, permettant aux apps Android et Windows de rester actives simultanément.", L"Windows y OpenWsa mantienen el foco de forma independiente, permitiendo que apps Android y Windows estén enfocadas a la vez." } },
            { { L"窗口焦点", L"視窗焦點", L"Window focus", L"ウィンドウ フォーカス", L"창 포커스", L"Fensterfokus", L"Focus de fenêtre", L"Foco de ventana" } },
            { { L"折叠项：在协作模式与独立模式间切换", L"展開項：在協作模式與獨立模式間切換", L"Expandable: Switch between Cooperative and Independent modes", L"展開項目：協調モードと独立モードの切り替え", L"확장 항목: 협력 모드와 독립 모드 간 전환", L"Erweiterbar: Zwischen kooperativem und unabhängigem Modus wechseln", L"Dépliable : basculer entre les modes coopératif et indépendant", L"Desplegable: alternar entre modo cooperativo e independiente" } },
            { { L"协作模式（窗口焦点）", L"協作模式（視窗焦點）", L"Cooperative mode (Window focus)", L"協調モード（ウィンドウ フォーカス）", L"협력 모드(창 포커스)", L"Kooperativer Modus (Fensterfokus)", L"Mode coopératif (Focus)", L"Modo cooperativo (Foco)" } },
            { { L"窗口焦点 > 仅一个 Windows 或 Android 应用拥有焦点", L"視窗焦點 > 僅一個 Windows 或 Android 應用程式擁有焦點", L"Window focus > Only one Windows or Android app holds focus", L"ウィンドウ フォーカス > Windows または Android アプリ 1 つのみフォーカス保持", L"창 포커스 > Windows 또는 Android 앱 중 하나만 포커스 유지", L"Fensterfokus > Nur eine Windows- oder Android-App hat den Fokus", L"Focus > Une seule app Windows ou Android a le focus", L"Foco > Solo una app de Windows o Android tiene el foco" } },
            { { L"独立模式（窗口焦点）", L"獨立模式（視窗焦點）", L"Independent mode (Window focus)", L"独立モード（ウィンドウ フォーカス）", L"독립 모드(창 포커스)", L"Unabhängiger Modus (Fensterfokus)", L"Mode indépendant (Focus)", L"Modo independiente (Foco)" } },
            { { L"窗口焦点 > Windows 与 Android 应用可同时保持焦点", L"視窗焦點 > Windows 與 Android 應用程式可同時保持焦點", L"Window focus > Windows and Android apps stay focused together", L"ウィンドウ フォーカス > Windows と Android アプリが同時にフォーカス保持", L"창 포커스 > Windows 및 Android 앱이 동시에 포커스 유지", L"Fensterfokus > Windows- und Android-Apps behalten gleichzeitig den Fokus", L"Focus > Les apps Windows et Android restent actives ensemble", L"Foco > Las apps de Windows y Android mantienen el foco juntas" } },
            { { L"OpenWsa 开源运行时", L"OpenWsa 開源執行環境", L"OpenWsa Open-Source Runtime", L"OpenWsa オープンソース ランタイム", L"OpenWsa 오픈 소스 런타임", L"OpenWsa Open-Source-Laufzeit", L"Runtime open-source OpenWsa", L"Entorno open-source OpenWsa" } },
            { { L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · 原版 Android 设置。", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · 原生 Android 設定。", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · Stock Android Settings.", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · 純正 Android 設定。", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · 순정 Android 설정.", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · Originale Android-Einstellungen.", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · Paramètres Android d'origine.", L"Android 15 QPR2 (API 35) · Linux 6.6 LTS · Ajustes de Android originales." } },
            { { L"Android 15 QPR2 · Linux 6.6 LTS 系统架构信息", L"Android 15 QPR2 · Linux 6.6 LTS 系統架構資訊", L"Android 15 QPR2 · Linux 6.6 LTS runtime architecture", L"Android 15 QPR2 · Linux 6.6 LTS ランタイム構成情報", L"Android 15 QPR2 · Linux 6.6 LTS 시스템 아키텍처 정보", L"Android 15 QPR2 · Linux 6.6 LTS Laufzeitarchitektur", L"Architecture Android 15 QPR2 · Linux 6.6 LTS", L"Arquitectura Android 15 QPR2 · Linux 6.6 LTS" } },
            { { L"本地网络访问", L"區域網路存取", L"Local network access", L"ローカル ネットワーク アクセス", L"로컬 네트워크 액세스", L"Lokaler Netzwerkzugriff", L"Accès au réseau local", L"Acceso a red local" } },
            { { L"开启后允许应用与同一局域网设备及宿主机互通；关闭则进入防火墙隔离模式（仅保留公网访问，阻断内外网互通）。更改将在重新启动 OpenWsa 后生效。", L"開啟後允許應用程式與同一區域網路裝置及主機互通；關閉則進入防火牆隔離模式（僅保留公網存取，阻斷內外網互通）。變更將在重新啟動 OpenWsa 後生效。", L"Allow apps to reach LAN devices and the host PC. Turn off for firewall isolation (Internet only, blocks LAN/host). Restart OpenWsa to apply.", L"オンにすると同一 LAN 上の機器やホスト PC と通信できます。オフにするとファイアウォール隔離モードになります。変更は OpenWsa の再起動後に有効になります。", L"켜면 같은 LAN 장치 및 호스트 PC와 통신할 수 있습니다. 끄면 방화벽 격리 모드(인터넷만 허용)로 전환됩니다. OpenWsa 재시작 후 적용됩니다.", L"Erlaubt Apps Zugriff auf LAN-Geräte und Host-PC. Aus aktiviert Firewall-Isolation (nur Internet). Wird nach Neustart von OpenWsa wirksam.", L"Autorise l'accès aux appareils LAN et à l'hôte. Désactivé : mode isolation pare-feu (Internet seul). Prend effet après redémarrage d'OpenWsa.", L"Permite a las apps comunicarse con la red local y el PC anfitrión. Desactivado: aislamiento por firewall (solo Internet). Requiere reiniciar OpenWsa." } },
            { { L"同步 Windows 位置", L"同步 Windows 位置", L"Sync Windows location", L"Windows の位置情報を同期", L"Windows 위치 동기화", L"Windows-Standort synchronisieren", L"Synchroniser la localisation Windows", L"Sincronizar ubicación de Windows" } },
            { { L"默认关闭。开启后将 Windows 系统定位同步至 Android 子系统，关闭时不会调用 Windows 定位服务。更改立即生效。", L"預設關閉。開啟後將 Windows 系統定位同步至 Android 子系統，關閉時不會呼叫 Windows 定位服務。變更立即生效。", L"Off by default. Syncs Windows location to Android when enabled; does not query Windows Location when off. Takes effect immediately.", L"既定ではオフです。オンにすると Windows の位置情報を Android に同期します。変更は即座に反映されます。", L"기본값은 꺼짐입니다. 켜면 Windows 위치를 Android에 동기화하며, 끄면 위치 서비스를 호출하지 않습니다. 즉시 적용됩니다.", L"Standardmäßig aus. Synchronisiert den Windows-Standort mit Android. Bei Aus wird der Standortdienst nicht abgefragt. Sofort wirksam.", L"Désactivé par défaut. Synchronise la position Windows vers Android lorsqu'il est activé. Effet immédiat.", L"Desactivado por defecto. Sincroniza la ubicación de Windows con Android al activarlo. Surte efecto de inmediato." } },
            { { L"Vulkan 驱动程序", L"Vulkan 驅動程式", L"Vulkan driver", L"Vulkan ドライバー", L"Vulkan 드라이버", L"Vulkan-Treiber", L"Pilote Vulkan", L"Controlador Vulkan" } },
            { { L"选择要为 Android™ 应用启用的 Vulkan 驱动程序（选「无」将仅使用 OpenGL ES 渲染；更改将在重新启动 OpenWsa 后生效）。", L"選擇要為 Android™ 應用程式啟用的 Vulkan 驅動程式（選「無」將僅使用 OpenGL ES 轉譯；變更將在重新啟動 OpenWsa 後生效）。", L"Choose the Vulkan driver for Android™ apps (select 'None' to use OpenGL ES only; takes effect after restarting OpenWsa).", L"Android™ アプリで使用する Vulkan ドライバーを選択します（「なし」では OpenGL ES のみ使用。OpenWsa の再起動後に有効）。", L"Android™ 앱에 사용할 Vulkan 드라이버를 선택합니다('없음' 선택 시 OpenGL ES만 사용, OpenWsa 재시작 후 적용).", L"Vulkan-Treiber für Android™-Apps wählen ('Keine' nutzt nur OpenGL ES; wird nach Neustart von OpenWsa wirksam).", L"Choisissez le pilote Vulkan pour les apps Android™ ('Aucun' utilise uniquement OpenGL ES ; effectif après redémarrage).", L"Elige el controlador Vulkan para las apps Android™ ('Ninguno' usa solo OpenGL ES; requiere reiniciar OpenWsa)." } },
            { { L"共享用户文件夹", L"共用使用者資料夾", L"Share user folders", L"ユーザー フォルダーを共有", L"사용자 폴더 공유", L"Benutzerordner freigeben", L"Partager les dossiers utilisateur", L"Compartir carpetas de usuario" } },
            { { L"允许 OpenWsa 访问 Windows 用户文件夹，如文档和图片。更改将在你重新启动 OpenWsa 后生效。", L"允許 OpenWsa 存取 Windows 使用者資料夾，如文件與圖片。變更將在您重新啟動 OpenWsa 後生效。", L"Allow OpenWsa to access Windows user folders such as Documents and Pictures. Changes take effect after restarting OpenWsa.", L"ドキュメントやピクチャなどの Windows ユーザー フォルダーへのアクセスを許可します。OpenWsa の再起動後に有効になります。", L"문서 및 사진 같은 Windows 사용자 폴더에 대한 OpenWsa 액세스를 허용합니다. OpenWsa를 다시 시작한 후 적용됩니다.", L"Erlaubt OpenWsa den Zugriff auf Windows-Benutzerordner wie Dokumente und Bilder. Wird nach Neustart von OpenWsa wirksam.", L"Autorise OpenWsa à accéder aux dossiers Windows tels que Documents et Images. Prend effet après redémarrage d'OpenWsa.", L"Permite a OpenWsa acceder a carpetas de usuario de Windows como Documentos e Imágenes. Requiere reiniciar OpenWsa." } },
            { { L"更改文件夹", L"變更資料夾", L"Change folder", L"フォルダーを変更", L"폴더 변경", L"Ordner ändern", L"Changer de dossier", L"Cambiar carpeta" } },
            { { L"还原默认值", L"還原預設值", L"Restore default", L"既定値に戻す", L"기본값 복원", L"Standard wiederherstellen", L"Rétablir par défaut", L"Restaurar predeterminado" } },
            { { L"桥接与共享", L"橋接與共用", L"Bridging & sharing", L"ブリッジと共有", L"브리지 및 공유", L"Brücke & Freigabe", L"Pont et partage", L"Puente y uso compartido" } },
            { { L"折叠项：本地网络访问（防火墙隔离）、Vulkan 与共享文件夹", L"展開項：區域網路存取（防火牆隔離）、Vulkan 與共用資料夾", L"Expandable: Local network access (firewall isolation), Vulkan, and shared folders", L"展開項目：ローカル ネットワーク、Vulkan、共有フォルダー", L"확장 항목: 로컬 네트워크(방화벽 격리), Vulkan 및 공유 폴더", L"Erweiterbar: Lokales Netzwerk (Firewall), Vulkan und freigegebene Ordner", L"Dépliable : réseau local (pare-feu), Vulkan et dossiers partagés", L"Desplegable: red local (firewall), Vulkan y carpetas compartidas" } },
            { { L"桥接与共享 > 开启局域网互通，或关闭进入防火墙隔离模式", L"橋接與共用 > 開啟區域網路互通，或關閉進入防火牆隔離模式", L"Bridging & sharing > Enable LAN access or firewall isolation mode", L"ブリッジと共有 > LAN 通信を有効化、またはファイアウォール隔離モード", L"브리지 및 공유 > LAN 통신 사용 또는 방화벽 격리 모드", L"Brücke & Freigabe > LAN-Zugriff oder Firewall-Isolationsmodus", L"Pont et partage > Accès LAN ou isolation pare-feu", L"Puente y uso compartido > Acceso LAN o aislamiento por firewall" } },
            { { L"桥接与共享 > 选择 Android 应用的 Vulkan 驱动（系统默认 / 无）", L"橋接與共用 > 選擇 Android 應用程式的 Vulkan 驅動（系統預設 / 無）", L"Bridging & sharing > Select Vulkan driver (System default / None)", L"ブリッジと共有 > Vulkan ドライバー選択（システム既定 / なし）", L"브리지 및 공유 > Vulkan 드라이버 선택(시스템 기본값 / 없음)", L"Brücke & Freigabe > Vulkan-Treiber wählen (Systemstandard / Keine)", L"Pont et partage > Pilote Vulkan (Par défaut / Aucun)", L"Puente y uso compartido > Controlador Vulkan (Predeterminado / Ninguno)" } },
            { { L"桥接与共享 > 共享 Windows 用户文件夹并更改共享目录", L"橋接與共用 > 共用 Windows 使用者資料夾並變更共用目錄", L"Bridging & sharing > Share Windows user folders and change directory", L"ブリッジと共有 > Windows ユーザー フォルダーの共有とディレクトリ変更", L"브리지 및 공유 > Windows 사용자 폴더 공유 및 디렉터리 변경", L"Brücke & Freigabe > Windows-Benutzerordner freigeben und Pfad ändern", L"Pont et partage > Partager les dossiers Windows et modifier le chemin", L"Puente y uso compartido > Compartir carpetas Windows y cambiar ruta" } },
            { { L"搜索 OpenWsa 应用或设置功能...", L"搜尋 OpenWsa 應用程式或設定功能...", L"Search OpenWsa apps or settings...", L"OpenWsa アプリや設定を検索...", L"OpenWsa 앱 또는 설정 검색...", L"OpenWsa-Apps oder Einstellungen suchen...", L"Rechercher des apps ou paramètres OpenWsa...", L"Buscar apps o ajustes de OpenWsa..." } },
            { { L"搜索应用或功能", L"搜尋應用程式或功能", L"Search apps or settings", L"アプリや設定を検索", L"앱 또는 설정 검색", L"Apps oder Einstellungen suchen", L"Rechercher des apps ou paramètres", L"Buscar apps o ajustes" } },
            { { L"已找到 0 个应用", L"已找到 0 個應用程式", L"0 apps found", L"0 個のアプリが見つかりました", L"앱 0개 찾음", L"0 Apps gefunden", L"0 application trouvée", L"0 aplicaciones encontradas" } },
            { { L"刷新已安装的应用", L"重新整理已安裝的應用程式", L"Refresh installed apps", L"インストール済みアプリを更新", L"설치된 앱 새로 고침", L"Installierte Apps aktualisieren", L"Actualiser les applications installées", L"Actualizar aplicaciones instaladas" } },
            { { L"已找到 ", L"已找到 ", L"Found ", L"検出: ", L"찾은 앱 ", L"Gefunden: ", L"Trouvées : ", L"Encontradas: " } },
            { { L" 个应用", L" 個應用程式", L" apps", L" 個のアプリ", L"개", L" Apps", L" applications", L" aplicaciones" } },
            { { L"OpenWsa 未运行", L"OpenWsa 未執行", L"OpenWsa is not running", L"OpenWsa は実行されていません", L"OpenWsa가 실행 중이 아닙니다", L"OpenWsa wird nicht ausgeführt", L"OpenWsa n'est pas en cours d'exécution", L"OpenWsa no se está ejecutando" } },
            { { L"启动 OpenWsa", L"啟動 OpenWsa", L"Start OpenWsa", L"OpenWsa を起動", L"OpenWsa 시작", L"OpenWsa starten", L"Démarrer OpenWsa", L"Iniciar OpenWsa" } },
            { { L"启动 OpenWsa 或打开任意 Android 应用后，点击右侧刷新按钮即可查看全部已安装应用。", L"啟動 OpenWsa 或開啟任意 Android 應用程式後，點擊右側重新整理按鈕即可檢視全部已安裝應用程式。", L"Start OpenWsa or launch any Android app, then click Refresh to view all installed apps.", L"OpenWsa または Android アプリを起動後、右上の更新ボタンをクリックするとインストール済みアプリが表示されます。", L"OpenWsa 또는 Android 앱을 시작한 후 오른쪽 새로 고침 버튼을 클릭하면 설치된 모든 앱을 볼 수 있습니다.", L"Starten Sie OpenWsa oder eine Android-App und klicken Sie auf Aktualisieren, um alle installierten Apps anzuzeigen.", L"Démarrez OpenWsa ou lancez une app Android, puis cliquez sur Actualiser pour voir toutes les apps installées.", L"Inicia OpenWsa o abre cualquier app Android y haz clic en Actualizar para ver todas las apps instaladas." } },
            { { L"应用选项菜单", L"應用程式選項選單", L"App options menu", L"アプリ オプション メニュー", L"앱 옵션 메뉴", L"App-Optionsmenü", L"Menu d'options de l'application", L"Menú de opciones de la app" } },
            { { L"应用设置", L"應用程式設定", L"App settings", L"アプリ設定", L"앱 설정", L"App-Einstellungen", L"Paramètres de l'app", L"Ajustes de la app" } },
            { { L"强制停止", L"強制停止", L"Force stop", L"強制停止", L"강제 중지", L"Beenden erzwingen", L"Forcer l'arrêt", L"Forzar detención" } },
            { { L"面向 Windows 的独立开源 Android 运行环境（Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings）", L"面向 Windows 的獨立開源 Android 執行環境（Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings）", L"Independent open-source Android runtime for Windows (Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings)", L"Windows 向け独立オープンソース Android ランタイム（Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings）", L"Windows용 독립 오픈 소스 Android 런타임 (Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings)", L"Unabhängige Open-Source-Android-Laufzeit für Windows (Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings)", L"Environnement Android open-source indépendant pour Windows (Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings)", L"Entorno Android open-source independiente para Windows (Android 15 QPR2 · Linux 6.6 LTS · OpenWsaService / OpenWsaClient / OpenWsaSettings)" } },
            { { L"关于 OpenWsa 与版本信息", L"關於 OpenWsa 與版本資訊", L"About OpenWsa & version info", L"OpenWsa について・バージョン情報", L"OpenWsa 정보 및 버전", L"Über OpenWsa & Versionsinfo", L"À propos d'OpenWsa et version", L"Acerca de OpenWsa y versión" } },
            { { L"查看 OpenWsa 开源运行时版本与包信息", L"檢視 OpenWsa 開源執行環境版本與套件資訊", L"View OpenWsa runtime version and package info", L"OpenWsa ランタイムのバージョンとパッケージ情報を表示", L"OpenWsa 런타임 버전 및 패키지 정보 보기", L"OpenWsa-Laufzeitversion und Paketinfos anzeigen", L"Voir la version du runtime et les infos du paquet", L"Ver la versión del entorno y datos del paquete" } },
            { { L"OpenWsa 开源项目 · 独立自研宿主栈", L"OpenWsa 開源專案 · 獨立自研主機堆疊", L"OpenWsa Open-Source Project · Independent Host Stack", L"OpenWsa オープンソース プロジェクト · 独自ホスト スタック", L"OpenWsa 오픈 소스 프로젝트 · 독립 호스트 스택", L"OpenWsa Open-Source-Projekt · Unabhängiger Host-Stack", L"Projet open-source OpenWsa · Pile hôte indépendante", L"Proyecto open-source OpenWsa · Pila anfitriona independiente" } },
            { { L"GitHub 开源仓库", L"GitHub 開源倉庫", L"GitHub Repository", L"GitHub リポジトリ", L"GitHub 저장소", L"GitHub-Repository", L"Dépôt GitHub", L"Repositorio en GitHub" } },
            { { L"喜欢 OpenWsa 吗？欢迎前往 GitHub 点亮 Star 支持项目发展", L"喜歡 OpenWsa 嗎？歡迎前往 GitHub 點亮 Star 支持專案發展", L"Enjoying OpenWsa? Star the repository on GitHub to support the project", L"OpenWsa を気に入りましたか？GitHub で Star を付けて開発を応援してください", L"OpenWsa가 마음에 드시나요? GitHub에서 Star를 눌러 프로젝트를 응원해 주세요", L"Gefällt Ihnen OpenWsa? Geben Sie dem Projekt einen Star auf GitHub", L"Vous aimez OpenWsa ? Ajoutez une étoile sur GitHub pour soutenir le projet", L"¿Te gusta OpenWsa? Danos una estrella en GitHub para apoyar el proyecto" } },
            { { L"前往 GitHub", L"前往 GitHub", L"Star on GitHub", L"GitHub を開く", L"GitHub 열기", L"Auf GitHub öffnen", L"Ouvrir GitHub", L"Abrir en GitHub" } },
            { { L"打开 OpenWsa GitHub 仓库（Star 与源码）", L"開啟 OpenWsa GitHub 倉庫（Star 與原始碼）", L"Open OpenWsa GitHub repository (Star & source code)", L"OpenWsa GitHub リポジトリを開く（Star・ソースコード）", L"OpenWsa GitHub 저장소 열기 (Star 및 소스 코드)", L"OpenWsa GitHub-Repository öffnen (Star & Quellcode)", L"Ouvrir le dépôt GitHub OpenWsa (Star et code source)", L"Abrir repositorio de OpenWsa en GitHub (Star y código fuente)" } },
            { { L"欢迎参与开发与反馈", L"歡迎參與開發與回饋", L"Contribute & Feedback", L"開発への参加・フィードバック", L"개발 참여 및 피드백", L"Mitwirken & Feedback", L"Contribuer et retours", L"Contribuir y comentarios" } },
            { { L"遇到问题、有功能建议或想提交 PR？欢迎在 GitHub 一起共建 OpenWsa", L"遇到問題、有功能建議或想提交 PR？歡迎在 GitHub 一起共建 OpenWsa", L"Found a bug, have an idea, or want to submit a PR? Developers and contributors are welcome on GitHub", L"バグ報告、機能要望、PR の投稿など、GitHub での開発参加をお待ちしています", L"버그 제보, 기능 제안 또는 PR 기여를 원하시나요? GitHub에서 함께 OpenWsa를 만들어가요", L"Bug gefunden, Idee oder Pull Request? Entwickler und Mitwirkende sind auf GitHub herzlich willkommen", L"Un bug, une suggestion ou une PR ? Les développeurs et contributeurs sont les bienvenus sur GitHub", L"¿Encontraste un error, tienes una idea o quieres enviar un PR? ¡Todos los desarrolladores son bienvenidos en GitHub!" } },
            { { L"提交反馈 / PR", L"提交回饋 / PR", L"Issues & PRs", L"Issue / PR へ", L"이슈 / PR 열기", L"Issues & PRs", L"Issues et PR", L"Issues y PRs" } },
            { { L"提交 Bug 反馈、功能建议或参与开源贡献", L"提交 Bug 回饋、功能建議或參與開源貢獻", L"Report issues, request features, or contribute code", L"バグ報告、機能要望、コード貢献に参加", L"버그 제보, 기능 요청 또는 코드 기여", L"Fehler melden, Funktionen vorschlagen oder Code beitragen", L"Signaler un bug, proposer une fonctionnalité ou contribuer", L"Reportar errores, sugerir funciones o contribuir con código" } },
            { { L"电源正常", L"電源正常", L"Power OK", L"電源正常", L"전원 정상", L"Strom OK", L"Alimentation OK", L"Energía OK" } },
            { { L"交流电源", L"交流電源", L"AC power", L"AC 電源", L"AC 전원", L"Netzbetrieb", L"Secteur", L"Corriente CA" } },
            { { L"充电中 ", L"充電中 ", L"Charging ", L"充電中 ", L"충전 중 ", L"Lädt ", L"En charge ", L"Cargando " } },
            { { L"电池 ", L"電池 ", L"Battery ", L"バッテリー ", L"배터리 ", L"Akku ", L"Batterie ", L"Batería " } },
            { { L"飞行模式（双向同步 Windows）", L"飛航模式（雙向同步 Windows）", L"Airplane mode (Two-way Windows sync)", L"機内モード（Windows 双方向同期）", L"비행기 모드(Windows 양방향 동기화)", L"Flugzeugmodus (2-Wege-Windows-Sync)", L"Mode Avion (Synchro bidirectionnelle Windows)", L"Modo avión (Sincronización bidireccional)" } },
            { { L"电脑与 Android 任一端开关飞行模式，另一端自动实时同步", L"電腦與 Android 任一端開關飛航模式，另一端自動即時同步", L"Toggling airplane mode on either PC or Android syncs automatically in real time", L"PC と Android のどちらで機内モードを切り替えても、もう一方へ即座に同期します", L"PC 또는 Android 어느 쪽에서 비행기 모드를 전환해도 실시간으로 자동 동기화됩니다", L"Das Umschalten des Flugzeugmodus auf PC oder Android wird sofort bidirektional synchronisiert", L"Activer ou désactiver le mode Avion sur PC ou Android se synchronise en temps réel", L"Activar o desactivar el modo avión en PC o Android se sincroniza al instante" } },
            { { L"系统声音（双向桥接 Windows 音量）", L"系統音效（雙向橋接 Windows 音量）", L"System audio (Two-way Windows volume bridge)", L"システム音量（Windows 音量と双方向連携）", L"시스템 오디오(Windows 볼륨 양방향 연동)", L"Systemaudio (2-Wege-Windows-Lautstärke)", L"Audio système (Pont volume Windows)", L"Audio del sistema (Puente de volumen Windows)" } },
            { { L"与任务栏、键盘音量键 1:1 双向联动，无双重衰减", L"與工作列、鍵盤音量鍵 1:1 雙向連動，無雙重衰減", L"1:1 two-way sync with taskbar and keyboard volume keys without double attenuation", L"タスクバーやキーボード音量キーと 1:1 で双方向連動（二重減衰なし）", L"작업 표시줄 및 키보드 볼륨 키와 1:1 양방향 연동(이중 감쇠 없음)", L"1:1-Synchronisation mit Taskleiste und Lautstärketasten ohne doppelte Dämpfung", L"Synchro 1:1 avec la barre des tâches et les touches de volume sans double atténuation", L"Sincronización 1:1 con barra de tareas y teclas de volumen sin doble atenuación" } },
            { { L"当前无 Android 媒体播放", L"目前無 Android 媒體播放", L"No Android media playing", L"再生中の Android メディアはありません", L"재생 중인 Android 미디어 없음", L"Keine Android-Medienwiedergabe", L"Aucun média Android en lecture", L"Sin medios Android reproduciéndose" } },
            { { L"Android 媒体播放自动同步至 Windows 11 系统媒体控制 (SMTC)", L"Android 媒體播放自動同步至 Windows 11 系統媒體控制 (SMTC)", L"Android media playback syncs automatically to Windows 11 System Media Controls (SMTC)", L"Android のメディア再生を Windows 11 システム メディア コントロール (SMTC) に自動同期", L"Android 미디어 재생이 Windows 11 시스템 미디어 제어(SMTC)에 자동 동기화됩니다", L"Android-Medienwiedergabe wird automatisch mit Windows 11 SMTC synchronisiert", L"La lecture média Android est synchronisée automatiquement avec Windows 11 SMTC", L"La reproducción Android se sincroniza automáticamente con los controles de Windows 11 (SMTC)" } },
            { { L"隐私权限实时监测", L"隱私權限即時監測", L"Live privacy monitor", L"プライバシー権限リアルタイム監視", L"개인정보 권한 실시간 모니터링", L"Live-Datenschutzüberwachung", L"Surveillance de confidentialité en direct", L"Monitor de privacidad en vivo" } },
            { { L"当前无应用调用麦克风、摄像头或定位", L"目前無應用程式呼叫麥克風、相機或定位", L"No apps currently using microphone, camera, or location", L"マイク、カメラ、位置情報を使用中のアプリはありません", L"현재 마이크, 카메라 또는 위치를 사용하는 앱이 없습니다", L"Derzeit nutzt keine App Mikrofon, Kamera oder Standort", L"Aucune application n'utilise le micro, la caméra ou la localisation", L"Ninguna app usa actualmente micrófono, cámara o ubicación" } },
            { { L"Windows Hello 生物识别桥接", L"Windows Hello 生物辨識橋接", L"Windows Hello biometric bridge", L"Windows Hello 生体認証ブリッジ", L"Windows Hello 생체 인식 브리지", L"Windows Hello Biometrie-Brücke", L"Pont biométrique Windows Hello", L"Puente biométrico Windows Hello" } },
            { { L"Android 生物识别弹窗自动桥接至本机 Windows Hello（指纹 / 人脸 / PIN）", L"Android 生物辨識彈窗自動橋接至本機 Windows Hello（指紋 / 臉部 / PIN）", L"Android biometric prompts automatically bridge to native Windows Hello (Fingerprint / Face / PIN)", L"Android の生体認証ダイアログを Windows Hello（指紋 / 顔 / PIN）へ自動ブリッジ", L"Android 생체 인식 창이 Windows Hello(지문 / 얼굴 / PIN)로 자동 연결됩니다", L"Android-Biometrieabfragen werden automatisch an Windows Hello (Fingerabdruck / Gesicht / PIN) weitergeleitet", L"Les invites biométriques Android passent automatiquement par Windows Hello (Empreinte / Visage / PIN)", L"Los avisos biométricos de Android se conectan automáticamente a Windows Hello (Huella / Rostro / PIN)" } },
            { { L"测试验证", L"測試驗證", L"Test auth", L"認証テスト", L"인증 테스트", L"Testen", L"Tester", L"Probar" } },
            { { L"主题色 (Material You) 与深浅外观自动跟随 Windows 11 · 等待连接 OpenWsaSystemUI...", L"主題色 (Material You) 與深淺外觀自動跟隨 Windows 11 · 等待連線 OpenWsaSystemUI...", L"Material You accent & light/dark theme follow Windows 11 · Waiting for OpenWsaSystemUI...", L"アクセントカラーとライト/ダーク表示は Windows 11 に連動 · OpenWsaSystemUI 接続待機中...", L"Material You 테마색 및 밝기 모드가 Windows 11을 따름 · OpenWsaSystemUI 연결 대기 중...", L"Material You-Akzent & Design folgen Windows 11 · Warte auf OpenWsaSystemUI...", L"Couleur d'accentuation et thème suivent Windows 11 · En attente d'OpenWsaSystemUI...", L"El color Material You y el tema siguen a Windows 11 · Esperando a OpenWsaSystemUI..." } },
            { { L"Windows 原生桥接", L"Windows 原生橋接", L"Windows Native Bridge", L"Windows ネイティブ ブリッジ", L"Windows 네이티브 브리지", L"Windows Native Bridge", L"Pont natif Windows", L"Puente nativo de Windows" } },
            { { L"OpenWsaSystemUI 飞行模式、声音、媒体、隐私与 Windows Hello 桥接", L"OpenWsaSystemUI 飛航模式、音效、媒體、隱私與 Windows Hello 橋接", L"OpenWsaSystemUI airplane mode, audio, media, privacy & Windows Hello bridge", L"OpenWsaSystemUI 機内モード・音声・メディア・プライバシー・Windows Hello ブリッジ", L"OpenWsaSystemUI 비행기 모드, 오디오, 미디어, 개인정보 및 Windows Hello 브리지", L"OpenWsaSystemUI Flugzeugmodus-, Audio-, Medien-, Datenschutz- & Windows Hello-Brücke", L"Pont OpenWsaSystemUI : mode Avion, audio, médias, confidentialité et Windows Hello", L"Puente OpenWsaSystemUI de modo avión, audio, medios, privacidad y Windows Hello" } },
            { { L"电脑与 Android 双向同步飞行模式", L"電腦與 Android 雙向同步飛航模式", L"Two-way airplane mode sync between PC & Android", L"PC と Android 間で機内モードを双方向同期", L"PC와 Android 간 비행기 모드 양방향 동기화", L"2-Wege-Flugzeugmodus-Sync zwischen PC & Android", L"Synchro mode Avion entre PC et Android", L"Sincronización de modo avión entre PC y Android" } },
            { { L"与 Windows 任务栏/键盘音量 1:1 实时同步", L"與 Windows 工作列/鍵盤音量 1:1 即時同步", L"1:1 real-time sync with Windows taskbar/keyboard volume", L"Windows タスクバー・キーボード音量と 1:1 リアルタイム同期", L"Windows 작업 표시줄/키보드 볼륨과 1:1 실시간 동기화", L"1:1-Echtzeit-Sync mit Windows-Taskleiste/-Tastatur", L"Synchro 1:1 temps réel avec le volume Windows", L"Sincronización 1:1 en tiempo real con el volumen de Windows" } },
            { { L"媒体播放控制 (SMTC)", L"媒體播放控制 (SMTC)", L"Media playback controls (SMTC)", L"メディア再生コントロール (SMTC)", L"미디어 재생 제어(SMTC)", L"Mediensteuerung (SMTC)", L"Contrôles multimédias (SMTC)", L"Controles multimedia (SMTC)" } },
            { { L"Android 媒体同步至 Windows 11 系统媒体卡片", L"Android 媒體同步至 Windows 11 系統媒體卡片", L"Sync Android media to Windows 11 media card", L"Android メディアを Windows 11 メディア カードに同期", L"Android 미디어를 Windows 11 미디어 카드에 동기화", L"Android-Medien mit Windows 11-Medienkarte synchronisieren", L"Synchroniser les médias Android avec la carte Windows 11", L"Sincronizar medios Android con la tarjeta de Windows 11" } },
            { { L"实时监测 Android 麦克风、摄像头、定位调用", L"即時監測 Android 麥克風、相機、定位呼叫", L"Monitor Android mic, camera & location usage live", L"Android のマイク・カメラ・位置情報の使用をリアルタイム監視", L"Android 마이크, 카메라, 위치 사용 실시간 모니터링", L"Android-Mikrofon, -Kamera & -Standort live überwachen", L"Surveiller micro, caméra et localisation Android", L"Supervisar micrófono, cámara y ubicación Android" } },
            { { L"指纹、人脸、PIN 桥接", L"指紋、臉部、PIN 橋接", L"Fingerprint, Face, and PIN bridge", L"指紋・顔・PIN 認証ブリッジ", L"지문, 얼굴, PIN 브리지", L"Fingerabdruck-, Gesichts- & PIN-Brücke", L"Pont empreinte, visage et PIN", L"Puente de huella, rostro y PIN" } },
            { { L"正在唤起 Windows Hello 验证窗口...", L"正在喚起 Windows Hello 驗證視窗...", L"Launching Windows Hello prompt...", L"Windows Hello 認証画面を起動中...", L"Windows Hello 인증 창 호출 중...", L"Windows Hello-Abfrage wird geöffnet...", L"Ouverture de Windows Hello...", L"Abriendo ventana de Windows Hello..." } },
            { { L"Windows Hello 身份验证成功 ✓", L"Windows Hello 身分驗證成功 ✓", L"Windows Hello verified ✓", L"Windows Hello 認証成功 ✓", L"Windows Hello 인증 성공 ✓", L"Windows Hello bestätigt ✓", L"Authentification Windows Hello réussie ✓", L"Verificación de Windows Hello correcta ✓" } },
            { { L"主题色 (#%s) 与深浅外观自动跟随 Windows 11 · 已连接 OpenWsaSystemUI (%.1f MB)", L"主題色 (#%s) 與深淺外觀自動跟隨 Windows 11 · 已連線 OpenWsaSystemUI (%.1f MB)", L"Accent (#%s) & theme follow Windows 11 · Connected to OpenWsaSystemUI (%.1f MB)", L"アクセント (#%s) と外観は Windows 11 に連動 · OpenWsaSystemUI 接続済み (%.1f MB)", L"테마색(#%s) 및 모드가 Windows 11을 따름 · OpenWsaSystemUI 연결됨 (%.1f MB)", L"Akzent (#%s) & Design folgen Windows 11 · Verbunden mit OpenWsaSystemUI (%.1f MB)", L"Accent (#%s) et thème suivent Windows 11 · Connecté à OpenWsaSystemUI (%.1f Mo)", L"Color (#%s) y tema siguen a Windows 11 · Conectado a OpenWsaSystemUI (%.1f MB)" } },
            { { L"主题色与深浅外观自动跟随 Windows 11 · 子系统未运行或连接中", L"主題色與深淺外觀自動跟隨 Windows 11 · 子系統未執行或連線中", L"Accent & theme follow Windows 11 · Subsystem offline or connecting", L"アクセントと外観は Windows 11 に連動 · サブシステム未起動または接続中", L"테마색 및 모드가 Windows 11을 따름 · 하위 시스템 중지 또는 연결 중", L"Akzent & Design folgen Windows 11 · Subsystem offline oder verbindet", L"Accent et thème suivent Windows 11 · Sous-système hors ligne ou en connexion", L"Color y tema siguen a Windows 11 · Subsistema inactivo o conectando" } },
            { { L"当前已开启（Windows 与 Android 已同步断开无线电）", L"目前已開啟（Windows 與 Android 已同步中斷無線電）", L"Enabled (Windows & Android radios disconnected in sync)", L"オン（Windows と Android の無線通信を同期して切断済み）", L"켜짐 (Windows와 Android 무선이 동기화되어 꺼짐)", L"Aktiviert (Windows- & Android-Funkverbindungen synchron getrennt)", L"Activé (radios Windows et Android déconnectées en synchro)", L"Activado (radios de Windows y Android desconectadas)" } },
            { { L"正在调用：", L"正在呼叫：", L"Active: ", L"使用中：", L"사용 중: ", L"Aktiv: ", L"En cours : ", L"En uso: " } },
            { { L"麦克风", L"麥克風", L"Microphone", L"マイク", L"마이크", L"Mikrofon", L"Microphone", L"Micrófono" } },
            { { L"摄像头", L"相機", L"Camera", L"カメラ", L"카메라", L"Kamera", L"Caméra", L"Cámara" } },
            { { L"定位", L"定位", L"Location", L"位置情報", L"위치", L"Standort", L"Localisation", L"Ubicación" } },
            { { L"OpenWsa 桌面小组件", L"OpenWsa 桌面小工具", L"OpenWsa Desktop Widget", L"OpenWsa デスクトップ ウィジェット", L"OpenWsa 바탕 화면 위젯", L"OpenWsa Desktop-Widget", L"Widget de bureau OpenWsa", L"Widget de escritorio OpenWsa" } },
            { { L"未安装", L"未安裝", L"Pending", L"未インストール", L"미설치", L"Ausstehend", L"En attente", L"Pendientes" } },
            { { L"松手立即静默安装 APK", L"放開立即靜默安裝 APK", L"Drop to silently install APK", L"ドロップして APK をサイレント インストール", L"놓아서 APK 자동 설치", L"Loslassen zum stillen Installieren der APK", L"Déposer pour installer l'APK en arrière-plan", L"Suelta para instalar el APK en silencio" } },
            { { L"松手加入「未安装」队列（不开机）", L"放開加入「未安裝」佇列（不開機）", L"Drop to queue in Pending (without booting)", L"ドロップして未インストール キューに追加（起動しない）", L"놓아서 미설치 대기열에 추가(부팅 안 함)", L"Loslassen für Warteschlange (ohne Start)", L"Déposer dans la file d'attente (sans démarrer)", L"Suelta para encolar en Pendientes (sin iniciar)" } },
            { { L"发送到桌面快捷方式", L"傳送到桌面捷徑", L"Create desktop shortcut", L"デスクトップにショートカットを作成", L"바탕 화면 바로 가기 만들기", L"Desktop-Verknüpfung erstellen", L"Créer un raccourci sur le bureau", L"Crear acceso directo en el escritorio" } },
            { { L"移到最前面", L"移到最前面", L"Move to front", L"先頭に移動", L"맨 앞으로 이동", L"Nach vorne verschieben", L"Déplacer au début", L"Mover al principio" } },
            { { L"立即安装", L"立即安裝", L"Install now", L"今すぐインストール", L"지금 설치", L"Jetzt installieren", L"Installer maintenant", L"Instalar ahora" } },
            { { L"移出未安装列表", L"移出未安裝清單", L"Remove from pending list", L"未インストール一覧から削除", L"미설치 목록에서 제거", L"Aus Warteschlange entfernen", L"Retirer de la liste d'attente", L"Quitar de la lista pendiente" } },
            { { L"已在桌面创建快捷方式", L"已在桌面建立捷徑", L"Desktop shortcut created", L"デスクトップにショートカットを作成しました", L"바탕 화면 바로 가기가 생성되었습니다", L"Desktop-Verknüpfung erstellt", L"Raccourci créé sur le bureau", L"Acceso directo creado en el escritorio" } },
            { { L"创建快捷方式失败", L"建立捷徑失敗", L"Failed to create shortcut", L"ショートカットの作成に失敗しました", L"바로 가기 생성 실패", L"Verknüpfung konnte nicht erstellt werden", L"Échec de la création du raccourci", L"No se pudo crear el acceso directo" } },
            { { L"已加入「未安装」（未开机，点右上小点查看）", L"已加入「未安裝」（未開機，點右上小點檢視）", L"Queued in Pending (VM off; click top-right dot to view)", L"未インストールに追加しました（未起動・右上の点から確認）", L"미설치 대기열에 추가됨(VM 꺼짐, 우측 상단 점 클릭)", L"In Warteschlange (VM aus; Punkt oben rechts anklicken)", L"Ajouté en attente (VM éteinte ; cliquez sur le point en haut à droite)", L"Encolado en Pendientes (VM apagada; pulsa el punto superior derecho)" } },
            { { L"已加入安装队列（等待 ", L"已加入安裝佇列（等待 ", L"Queued for install (", L"インストール キューに追加（待機 ", L"설치 대기열에 추가됨(대기 ", L"Zur Installation eingereiht (", L"Mis en file d'installation (", L"Encolado para instalar (" } },
            { { L" 个）", L" 個）", L" waiting)", L" 件）", L"개)", L" wartend)", L" en attente)", L" en espera)" } },
            { { L"正在安装另一个应用，请稍候...", L"正在安裝另一個應用程式，請稍候...", L"Another app is installing, please wait...", L"別のアプリをインストール中です。お待ちください...", L"다른 앱을 설치 중입니다. 잠시 기다려 주세요...", L"Eine andere App wird installiert, bitte warten...", L"Une autre app est en cours d'installation...", L"Se está instalando otra app, espera..." } },
            { { L"正在安装 ", L"正在安裝 ", L"Installing ", L"インストール中: ", L"설치 중: ", L"Installiere ", L"Installation de ", L"Instalando " } },
            { { L"安装过程异常中断", L"安裝過程異常中斷", L"Installation interrupted unexpectedly", L"インストールが予期せず中断されました", L"설치가 예기치 않게 중단되었습니다", L"Installation unerwartet unterbrochen", L"Installation interrompue de manière inattendue", L"Instalación interrumpida inesperadamente" } },
            { { L" 安装成功", L" 安裝成功", L" installed", L" のインストール完了", L" 설치 완료", L" installiert", L" installé", L" instalado" } },
            { { L"APK 文件不存在", L"APK 檔案不存在", L"APK file not found", L"APK ファイルが見つかりません", L"APK 파일을 찾을 수 없습니다", L"APK-Datei nicht gefunden", L"Fichier APK introuvable", L"Archivo APK no encontrado" } },
            { { L"无法读取 APK 文件", L"無法讀取 APK 檔案", L"Unable to read APK file", L"APK ファイルを読み込めません", L"APK 파일을 읽을 수 없습니다", L"APK-Datei kann nicht gelesen werden", L"Impossible de lire le fichier APK", L"No se puede leer el archivo APK" } },
            { { L"无效 APK 安装包", L"無效 APK 安裝套件", L"Invalid APK package", L"無効な APK パッケージです", L"유효하지 않은 APK 패키지", L"Ungültiges APK-Paket", L"Paquet APK invalide", L"Paquete APK no válido" } },
            { { L"未找到 adb.exe", L"找不到 adb.exe", L"adb.exe not found", L"adb.exe が見つかりません", L"adb.exe를 찾을 수 없습니다", L"adb.exe nicht gefunden", L"adb.exe introuvable", L"No se encontró adb.exe" } },
            { { L"ADB 未授权，请在安卓弹窗中允许调试", L"ADB 未授權，請在 Android 彈窗中允許偵錯", L"ADB unauthorized. Please allow debugging in the Android prompt", L"ADB が未承認です。Android のダイアログでデバッグを許可してください", L"ADB 권한 없음. Android 팝업에서 디버깅을 허용하세요", L"ADB nicht autorisiert. Bitte Debugging im Android-Dialog erlauben", L"ADB non autorisé. Veuillez autoriser le débogage sur Android", L"ADB no autorizado. Permite la depuración en el aviso de Android" } },
            { { L"未连接到 ADB（请在高级设置开启 ADB 调试）", L"未連線到 ADB（請在進階設定開啟 ADB 偵錯）", L"Not connected to ADB (enable ADB debugging in Advanced settings)", L"ADB に未接続です（詳細設定で ADB デバッグを有効にしてください）", L"ADB에 연결되지 않음(고급 설정에서 ADB 디버깅 활성화 필요)", L"Nicht mit ADB verbunden (ADB-Debugging in erweiterten Einstellungen aktivieren)", L"Non connecté à ADB (activez le débogage ADB dans les paramètres avancés)", L"Sin conexión ADB (activa la depuración ADB en Configuración avanzada)" } },
            { { L"安装成功", L"安裝成功", L"Installed successfully", L"インストールに成功しました", L"설치 성공", L"Erfolgreich installiert", L"Installation réussie", L"Instalado correctamente" } },
            { { L"安装超时", L"安裝逾時", L"Installation timed out", L"インストールがタイムアウトしました", L"설치 시간 초과", L"Zeitüberschreitung bei der Installation", L"Délai d'installation dépassé", L"Tiempo de instalación agotado" } },
            { { L"未连接到子系统 ADB", L"未連線到子系統 ADB", L"Not connected to subsystem ADB", L"サブシステムの ADB に接続されていません", L"하위 시스템 ADB에 연결되지 않음", L"Nicht mit Subsystem-ADB verbunden", L"Non connecté à l'ADB du sous-système", L"Sin conexión con el ADB del subsistema" } },
            { { L"安装失败，请检查 APK", L"安裝失敗，請檢查 APK", L"Installation failed. Please check the APK", L"インストールに失敗しました。APK を確認してください", L"설치 실패. APK를 확인하세요", L"Installation fehlgeschlagen. Bitte APK prüfen", L"Échec de l'installation. Vérifiez l'APK", L"Error al instalar. Comprueba el APK" } },
            { { L"Windows Hello 不可用", L"Windows Hello 無法使用", L"Windows Hello is unavailable", L"Windows Hello は利用できません", L"Windows Hello를 사용할 수 없음", L"Windows Hello nicht verfügbar", L"Windows Hello indisponible", L"Windows Hello no disponible" } },
            { { L"此设备未配置 Windows Hello（PIN/指纹/人脸）", L"此裝置未設定 Windows Hello（PIN/指紋/臉部）", L"Windows Hello (PIN / Fingerprint / Face) is not configured on this PC", L"このデバイスには Windows Hello（PIN / 指紋 / 顔）が設定されていません", L"이 장치에 Windows Hello(PIN/지문/얼굴)가 설정되어 있지 않습니다", L"Windows Hello (PIN / Fingerabdruck / Gesicht) ist auf diesem Gerät nicht eingerichtet", L"Windows Hello (PIN / Empreinte / Visage) n'est pas configuré sur cet appareil", L"Windows Hello (PIN / Huella / Rostro) no está configurado en este equipo" } },
            { { L"OpenWsa 请求通过 Windows Hello 验证你的身份", L"OpenWsa 要求透過 Windows Hello 驗證您的身分", L"OpenWsa requests to verify your identity with Windows Hello", L"OpenWsa が Windows Hello による本人確認を要求しています", L"OpenWsa에서 Windows Hello로 본인 확인을 요청합니다", L"OpenWsa fordert eine Identitätsprüfung über Windows Hello an", L"OpenWsa demande à vérifier votre identité avec Windows Hello", L"OpenWsa solicita verificar tu identidad con Windows Hello" } },
            { { L"Windows Hello 身份验证成功", L"Windows Hello 身分驗證成功", L"Windows Hello verification succeeded", L"Windows Hello 認証に成功しました", L"Windows Hello 인증 성공", L"Windows Hello-Verifizierung erfolgreich", L"Vérification Windows Hello réussie", L"Verificación de Windows Hello exitosa" } },
            { { L"用户取消了 Windows Hello 验证", L"使用者取消了 Windows Hello 驗證", L"Windows Hello verification canceled by user", L"Windows Hello 認証がキャンセルされました", L"사용자가 Windows Hello 인증을 취소했습니다", L"Windows Hello-Verifizierung vom Benutzer abgebrochen", L"Vérification Windows Hello annulée par l'utilisateur", L"Verificación de Windows Hello cancelada por el usuario" } },
            { { L"Windows Hello 验证未通过", L"Windows Hello 驗證未通過", L"Windows Hello verification failed", L"Windows Hello 認証に失敗しました", L"Windows Hello 인증 실패", L"Windows Hello-Verifizierung fehlgeschlagen", L"Échec de la vérification Windows Hello", L"Error en la verificación de Windows Hello" } },
            { { L"Windows Hello 调用异常", L"Windows Hello 呼叫異常", L"Windows Hello invocation error", L"Windows Hello 呼び出しエラー", L"Windows Hello 호출 오류", L"Windows Hello-Aufruffehler", L"Erreur d'appel Windows Hello", L"Error al invocar Windows Hello" } },
            { { L"OpenWsa 生物识别验证", L"OpenWsa 生物辨識驗證", L"OpenWsa Biometric Verification", L"OpenWsa 生体認証", L"OpenWsa 생체 인식 인증", L"OpenWsa Biometrie-Prüfung", L"Vérification biométrique OpenWsa", L"Verificación biométrica OpenWsa" } },
            { { L"验证身份以解锁 OpenWsa", L"驗證身分以解鎖 OpenWsa", L"Verify your identity to unlock OpenWsa", L"本人確認して OpenWsa のロックを解除", L"본인을 확인하여 OpenWsa 잠금 해제", L"Identität zum Entsperren von OpenWsa bestätigen", L"Vérifiez votre identité pour déverrouiller OpenWsa", L"Verifica tu identidad para desbloquear OpenWsa" } },
            { { L"启动 Android", L"啟動 Android", L"Boot Android", L"Android を起動", L"Android 시작", L"Android starten", L"Démarrer Android", L"Iniciar Android" } },
            { { L"恢复模式", L"復原模式", L"Recovery mode", L"リカバリ モード", L"복구 모드", L"Wiederherstellungsmodus", L"Mode récupération", L"Modo recuperación" } },
            { { L"关机", L"關機", L"Power off", L"電源オフ", L"전원 끄기", L"Ausschalten", L"Éteindre", L"Apagar" } },
        };

        std::wstring ToLowerCopy(std::wstring s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            return s;
        }

        bool TryParseLangCode(const std::wstring& code, Lang& outLang)
        {
            const std::wstring lo = ToLowerCopy(code);
            if (lo.empty() || lo == L"auto") return false;
            if (lo == L"zh-tw" || lo == L"zh-hk" || lo == L"zh-mo" || lo.rfind(L"zh-hant", 0) == 0) { outLang = Lang::ZhTW; return true; }
            if (lo == L"zh-cn" || lo == L"zh-sg" || lo.rfind(L"zh-hans", 0) == 0 || lo == L"zh") { outLang = Lang::ZhCN; return true; }
            if (lo == L"en" || lo.rfind(L"en-", 0) == 0) { outLang = Lang::EnUS; return true; }
            if (lo == L"ja" || lo.rfind(L"ja-", 0) == 0) { outLang = Lang::JaJP; return true; }
            if (lo == L"ko" || lo.rfind(L"ko-", 0) == 0) { outLang = Lang::KoKR; return true; }
            if (lo == L"de" || lo.rfind(L"de-", 0) == 0) { outLang = Lang::DeDE; return true; }
            if (lo == L"fr" || lo.rfind(L"fr-", 0) == 0) { outLang = Lang::FrFR; return true; }
            if (lo == L"es" || lo.rfind(L"es-", 0) == 0) { outLang = Lang::EsES; return true; }
            return false;
        }

        const wchar_t* LangToCode(Lang lang)
        {
            switch (lang)
            {
            case Lang::ZhCN: return L"zh-CN";
            case Lang::ZhTW: return L"zh-TW";
            case Lang::EnUS: return L"en-US";
            case Lang::JaJP: return L"ja-JP";
            case Lang::KoKR: return L"ko-KR";
            case Lang::DeDE: return L"de-DE";
            case Lang::FrFR: return L"fr-FR";
            case Lang::EsES: return L"es-ES";
            default: return L"en-US";
            }
        }

        std::mutex g_mtx;
        bool g_initialized = false;
        Lang g_activeLang = Lang::ZhCN;
        std::wstring g_cliOverride;

        const std::unordered_map<std::wstring_view, const Entry*>& LookupMap()
        {
            static const auto* map = []() {
                auto* m = new std::unordered_map<std::wstring_view, const Entry*>();
                m->reserve(std::size(kEntries) * 2);
                for (const auto& e : kEntries)
                {
                    if (e.text[0] && e.text[0][0] != L'\0')
                        (*m)[std::wstring_view(e.text[0])] = &e;
                }
                return m;
            }();
            return *map;
        }

        void ResolveLocked()
        {
            Lang resolved = Lang::EnUS;
            if (!g_cliOverride.empty() && ToLowerCopy(g_cliOverride) != L"auto")
            {
                if (TryParseLangCode(g_cliOverride, resolved))
                {
                    g_activeLang = resolved;
                    g_initialized = true;
                    return;
                }
            }
            std::wstring regCode = GetConfiguredLangCode();
            if (TryParseLangCode(regCode, resolved))
            {
                g_activeLang = resolved;
            }
            else
            {
                g_activeLang = DetectSystemLang();
            }
            g_initialized = true;
        }
    }

    Lang DetectSystemLang()
    {
        ULONG numLangs = 0;
        ULONG bufLen = 0;
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, nullptr, &bufLen) && bufLen > 0)
        {
            std::vector<wchar_t> buf(bufLen, L'\0');
            if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, buf.data(), &bufLen))
            {
                const wchar_t* p = buf.data();
                while (*p)
                {
                    Lang parsed = Lang::EnUS;
                    if (TryParseLangCode(p, parsed))
                        return parsed;
                    p += wcslen(p) + 1;
                }
            }
        }
        LANGID lid = GetUserDefaultUILanguage();
        switch (PRIMARYLANGID(lid))
        {
        case LANG_CHINESE:
            return (SUBLANGID(lid) == SUBLANG_CHINESE_TRADITIONAL || SUBLANGID(lid) == SUBLANG_CHINESE_HONGKONG || SUBLANGID(lid) == SUBLANG_CHINESE_MACAU)
                ? Lang::ZhTW : Lang::ZhCN;
        case LANG_JAPANESE: return Lang::JaJP;
        case LANG_KOREAN:   return Lang::KoKR;
        case LANG_GERMAN:   return Lang::DeDE;
        case LANG_FRENCH:   return Lang::FrFR;
        case LANG_SPANISH:  return Lang::EsES;
        default:            return Lang::EnUS;
        }
    }

    std::wstring GetConfiguredLangCode()
    {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return L"auto";
        wchar_t buf[64]{};
        DWORD cb = sizeof(buf);
        DWORD type = 0;
        LONG rc = RegQueryValueExW(hKey, kRegValue, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb);
        RegCloseKey(hKey);
        if (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0] != L'\0')
        {
            std::wstring v(buf);
            if (ToLowerCopy(v) == L"auto") return L"auto";
            Lang parsed = Lang::EnUS;
            if (TryParseLangCode(v, parsed)) return LangToCode(parsed);
        }
        return L"auto";
    }

    bool SetConfiguredLangCode(const std::wstring& code)
    {
        std::wstring normalized = L"auto";
        Lang parsed = Lang::EnUS;
        if (ToLowerCopy(code) != L"auto" && TryParseLangCode(code, parsed))
            normalized = LangToCode(parsed);

        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
            return false;
        const DWORD cb = static_cast<DWORD>((normalized.size() + 1) * sizeof(wchar_t));
        LONG rc = RegSetValueExW(hKey, kRegValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(normalized.c_str()), cb);
        RegCloseKey(hKey);
        if (rc == ERROR_SUCCESS)
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            g_cliOverride.clear();
            ResolveLocked();
            return true;
        }
        return false;
    }

    void Initialize(const wchar_t* cmdLine)
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_cliOverride.clear();
        if (cmdLine && *cmdLine)
        {
            std::wstring cl(cmdLine);
            std::wstring lo = ToLowerCopy(cl);
            size_t pos = lo.find(L"--lang=");
            if (pos != std::wstring::npos)
            {
                size_t start = pos + 7;
                size_t end = start;
                while (end < cl.size() && !std::iswspace(cl[end]) && cl[end] != L'"') ++end;
                if (end > start) g_cliOverride = cl.substr(start, end - start);
            }
        }
        ResolveLocked();
    }

    void Reload()
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        ResolveLocked();
    }

    Lang GetActiveLang()
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        if (!g_initialized) ResolveLocked();
        return g_activeLang;
    }

    const wchar_t* GetActiveLangCode()
    {
        return LangToCode(GetActiveLang());
    }

    const std::vector<LanguageOption>& GetLanguageOptions()
    {
        static const std::vector<LanguageOption> kOpts = {
            { L"auto",  L"跟随 Windows 系统", true  },
            { L"zh-CN", L"简体中文",          false },
            { L"zh-TW", L"繁體中文",          false },
            { L"en-US", L"English",           false },
            { L"ja-JP", L"日本語",            false },
            { L"ko-KR", L"한국어",            false },
            { L"de-DE", L"Deutsch",           false },
            { L"fr-FR", L"Français",          false },
            { L"es-ES", L"Español",           false },
        };
        return kOpts;
    }

    const wchar_t* Tr(const wchar_t* zhCn)
    {
        if (!zhCn || !*zhCn) return zhCn;
        const Lang lang = GetActiveLang();
        if (lang == Lang::ZhCN) return zhCn;
        const auto& m = LookupMap();
        auto it = m.find(std::wstring_view(zhCn));
        if (it == m.end() || !it->second) return zhCn;
        const int idx = static_cast<int>(lang);
        if (idx >= 0 && idx < static_cast<int>(Lang::Count) && it->second->text[idx] && it->second->text[idx][0] != L'\0')
            return it->second->text[idx];
        const int enIdx = static_cast<int>(Lang::EnUS);
        if (it->second->text[enIdx] && it->second->text[enIdx][0] != L'\0')
            return it->second->text[enIdx];
        return zhCn;
    }

    SelfTestResult RunSelfTest()
    {
        SelfTestResult r{};
        r.totalKeys = std::size(kEntries);
        for (const auto& e : kEntries)
        {
            for (int i = 0; i < static_cast<int>(Lang::Count); ++i)
            {
                if (!e.text[i] || e.text[i][0] == L'\0')
                    ++r.missingTranslations;
            }
        }
        r.summary = L"keys=" + std::to_wstring(r.totalKeys)
                  + L" langs=8 missing=" + std::to_wstring(r.missingTranslations)
                  + L" active=" + GetActiveLangCode()
                  + L" configured=" + GetConfiguredLangCode();
        return r;
    }
}
