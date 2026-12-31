# DvouPanel 0.9.11

DvouPanel je dvoupanelový správce souborů pro Windows 10 od verze 1703 a Windows 11 na x64. Pro Windows na ARM je k dispozici experimentální nativní sestavení ARM64. Oba panely používají systémový seznam souborů a mají vlastní záložky. Při prvním spuštění se vlevo otevřou Dokumenty a vpravo Stažené soubory. Aktivní panel má zvýrazněný rámeček.

## Instalace a spuštění

- **Instalace pro aktuálního uživatele.** Z vydání si stáhněte a spusťte `DvouPanel-Setup-0.9.11.exe` pro x64 nebo `DvouPanel-Setup-0.9.11-arm64.exe` pro ARM64. Spuštění na Windows ARM64 zatím nebylo ověřeno. Výchozí složka je `%LOCALAPPDATA%\Programs\DvouPanel`. Aplikaci pak otevřete z nabídky Start. Odinstalovat ji můžete v systémovém **Nastavení → Aplikace → Nainstalované aplikace**. Instalace novější verze do stejné složky zachová soubor nastavení i jeho umístění.
- **Přenosná verze.** Rozbalte `DvouPanel-0.9.11.zip` (x64) nebo `DvouPanel-0.9.11-arm64.zip` do složky s právem zápisu a spusťte `DvouPanel.exe`. Vedle programu ponechte složku `lang` a soubory `README-cz.md` a `README-en.md` pro překlady a nápovědu pod F1.

## Umístění a záložky

Nabídka **Umístění…** začíná položkou **Tento počítač**, po ní následují jednotky podle písmen, dostupné složky OneDrive a telefony zpřístupněné Průzkumníku přes CrossDevice. Oblíbené a připnuté složky Rychlého přístupu tvoří jednu skupinu seřazenou podle názvu. Ostatní položky jsou seřazené podle abecedy na konci. **Alt+F1** nabídku otevře vlevo, **Alt+F2** vpravo. V otevřené nabídce napište část názvu, klidně bez diakritiky, a zvýrazněnou položku otevřete klávesou **Enter**. **Backspace** zkrátí hledaný text a **Esc** nabídku zavře. Když zvolíte disk, který je otevřený v protějším panelu, otevře se stejná složka. U ostatních disků se otevře kořen. **Přejít → Tento počítač** otevře přehled disků v aktivním panelu.

Každý panel má vlastní záložky. Tlačítko **+** nebo **Ctrl+T** přidá záložku s aktuální složkou. Záložku můžete přetáhnout na jiné místo v panelu nebo zavřít prostředním tlačítkem myši. Historie procházení během práce patří konkrétní záložce. **Ctrl+W** zavře aktuální záložku, pokud v panelu zůstává další.

V tmavém režimu mají záložky obrys nahoře a po stranách. Vybraná záložka je zvýrazněná.

Přímo pod záložkami je cesta aktuální složky. Při najetí myší se název složky podtrhne. Kliknutím na nadřazenou složku v cestě ji otevřete. Pokud se celá cesta nevejde, skryté části najdete pod **…**. Cestu můžete upravit kliknutím do volného místa, poklepáním nebo zkratkou **Ctrl+L**. Enter cestu otevře a Esc editaci ukončí. Kliknutím prostředním tlačítkem na část cesty ji otevřete v nové záložce protějšího panelu. Při potvrzení vložené cesty DvouPanel odstraní vnější uvozovky, sjednotí lomítka a doplní existující proměnné prostředí ve tvaru `%USERNAME%` nebo `[USERNAME]`.

**Ctrl+Shift+O** otevře právě označenou složku v protějším panelu. Když není označená jedna složka, otevře aktuální složku.

Šipka pod tlačítkem **+** otevře seznam nedávných složek. Vybraná složka se otevře v panelu s touto šipkou. Nabídka **Přejít → Nedávné složky…** otevře stejný seznam pro aktivní panel. DvouPanel si ve výchozím nastavení pamatuje posledních 20 složek. V **Nastavení → Nastavení… → Počet nedávných složek** lze zadat číslo od 0 do 100. Hodnota **0** seznam vyprázdní a vypne ukládání dalších návštěv.

Tlačítko `\` přejde na kořen aktuálního disku nebo síťového sdílení. Tlačítko **..** a klávesa **Backspace** otevřou nadřazenou složku. Historie procházení je dostupná přes **Alt+šipka vlevo** a **Alt+šipka vpravo**.

## Registr Windows

V nabídce **Umístění…** v kterémkoli panelu vyberte **Registry**. Otevřete jednu z hlavních větví Windows a procházejte její klíče. Seznam ukazuje podklíče a názvy, typy a data hodnot. Přes **Ctrl+L** můžete zadat například cestu `registry:\HKEY_CURRENT_USER\Software`. Otevřené klíče se obnovují spolu s ostatními záložkami. V panelech i ve výsledcích hledání mají klíče ikonu složky a hodnoty ikony podle typu dat.

- **Ctrl+S** filtruje názvy klíčů a hodnot v otevřeném klíči. Zadejte část názvu nebo masku, například `*nastaveni*`. **Esc** filtr zruší.
- **Alt+F7** v registru otevře hledání od aktuálního klíče. Lze hledat v názvech klíčů, názvech hodnot i datech hodnot v podklíčích. Vybraný výsledek otevřete tlačítkem **Přejít na klíč**. **Nástroje → Hledat v registru…** je dostupné i ze seznamu souborů. Hledání v datech čte hodnoty do velikosti 1 MiB.
- **Soubor → Nový klíč registru…** (**F7**) vytvoří podklíč. **F2** přejmenuje vybraný klíč, **Shift+F4** přidá hodnotu a **F4** upraví hodnotu podporovaného typu.
- **Del** nebo **F8** po potvrzení trvale odstraní vybranou položku. Při odstranění klíče se smažou i jeho podklíče a hodnoty. Aplikace pracuje s vašimi oprávněními ve Windows a hlavní větve chrání před přejmenováním a odstraněním.
- **Soubor → Exportovat výběr registru…** uloží do `.reg` vybraný klíč s jeho hodnotami a podklíči nebo pouze vybranou hodnotu.

## Práce se soubory

1. V jednom panelu otevřete cílovou složku.
2. Ve druhém panelu vyberte soubor nebo více položek pomocí Ctrl nebo Shift.
3. Stiskněte **F5** pro kopírování nebo **F6** pro přesun. Dialog ukáže zdrojovou a cílovou složku a počet vybraných položek. Klávesou Enter potvrdíte předvolené **OK** a přidáte přenos do fronty. **Storno** operaci zruší. Při kolizi názvů zobrazí možnosti systém Windows.

Přenosy probíhají na pozadí v pořadí zadání. To platí i pro rozbalování při kopírování souborů z otevřeného ZIPu. V obou panelech můžete dál pracovat a zadávat další přenosy. Pokud už přenos probíhá nebo čeká, po přidání dalšího se fronta otevře a fokus zůstane v panelu. Frontu lze otevřít také ručně přes **Nástroje → Fronta přenosů…**. Ukáže probíhající i čekající operace a umožní čekající položky odebrat. Aktivní přenos lze zrušit v okně průběhu systému Windows.

V potvrzení kopírování přes **F5** volba **Přepsat pouze starší soubory** zkopíruje chybějící soubory a existující přepíše jen tehdy, když má zdroj novější datum změny. Při shodném čase zůstane cílový soubor zachován. Windows může požádat o potvrzení sloučení složek.

| Ovládání | Akce |
|---|---|
| Tab v seznamu souborů | Přepne do druhého panelu. |
| Alt+F1 / Alt+F2 | Otevře nabídku umístění levého nebo pravého panelu. |
| Ctrl+T / Ctrl+W | Přidá nebo zavře záložku v aktivním panelu. |
| Ctrl+Tab / Ctrl+Shift+Tab | Přepne na další nebo předchozí záložku. |
| Ctrl+L | Označí cestu aktivního panelu. Zadejte cestu ke složce, například `C:\repo` nebo `\\server\sdileni`, a potvrďte ji Enterem. Esc vrátí původní cestu. |
| Ctrl+Shift+O | Otevře označenou nebo aktuální složku v protějším panelu. |
| Backspace v seznamu | Otevře nadřazenou složku i po restartu. |
| Alt+šipka vlevo / vpravo | Zpět nebo vpřed v historii aktivní záložky. |
| Alt+šipka nahoru | Otevře nadřazenou složku. |
| Ctrl+R v seznamu | Obnoví obsah panelu. |
| Ctrl+S | Otevře rychlý filtr názvu. Enter vrátí kurzor do seznamu, Esc filtr vypne. |
| Ctrl+E | Zaměří příkazový řádek. Enter spustí zadaný příkaz. |
| Ctrl+Shift+Enter | Připojí do příkazového řádku úplnou cestu vybrané položky. Bez výběru vloží cestu otevřené složky. |
| Alt+F7 | Otevře okno hledání. Výchozí cesta je v aktivním panelu. |
| F3 | Otevře vybraný soubor v textovém prohlížeči. Další F3 otevře hledání a Enter najde další výskyt. |
| F1 | Otevře tento návod v jazyce aplikace, češtině nebo angličtině. |
| F4 | Otevře vybraný soubor v nastaveném editoru. Výchozí je `notepad.exe`. |
| Shift+F4 | Nabídne vytvoření nového souboru v aktivní složce. Z vybraného souboru převezme název s příponou a označí část před příponou. Po potvrzení nový soubor otevře v nastaveném editoru. |
| F5 / F6 | Zkopíruje nebo přesune vybrané položky do protějšího panelu. |
| F7 | Otevře dialog pro vytvoření složky. Název navrhne podle vybrané položky a u souboru vynechá příponu. |
| Del nebo F8 | Po potvrzení přesune vybrané položky do Koše. |
| Shift+Del | Vyžádá si potvrzení před trvalým odstraněním vybraných položek. Fokus je na **OK**. |
| Alt+Enter | Otevře systémové vlastnosti vybrané položky. |
| Alt+F4 | Ukončí DvouPanel. |
| Pravé tlačítko na položce | Otevře místní nabídku Windows pro danou položku. |

Pro F5 a F6 musí být v protějším panelu otevřená cílová složka souborového systému, například složka na disku nebo síťovém sdílení. V přehledu **Tento počítač** nejprve otevřete konkrétní jednotku. Při přerušení vícepoložkové operace mohou již dokončené položky zůstat v cíli.

Příkazový řádek dole spouští příkazy v konzoli Windows z právě otevřené složky aktivního panelu. Například `powershell` otevře PowerShell v této složce. Síťovou cestu konzole připojí jako dočasnou jednotku.

Když je kurzor v příkazovém řádku, šipky nahoru a dolů procházejí historii. Seznam nedávných příkazů otevřete šipkou vpravo u příkazového řádku, zkratkou **Alt+šipka dolů** v poli nebo přes **Přejít → Historie příkazového řádku…**. Klávesa Enter nebo poklepání v seznamu vloží vybraný příkaz do pole. Spustí se až Enterem v příkazovém řádku. Vybranou položku z historie odeberete tlačítkem **Odebrat z historie** nebo klávesou **Delete** v seznamu. Historie a nedávné složky se ukládají do souboru nastavení.

## Výběry

Nabídka **Vybrat** pracuje s položkami v aktivním panelu. Pro skupinu zadejte masku, například `*.txt;*.md`. Hvězdička odpovídá libovolnému počtu znaků a otazník jednomu znaku.

| Zkratka na numerické klávesnici | Akce |
|---|---|
| Num+ / Num- | Přidá nebo odebere položky odpovídající masce. |
| Ctrl+Num+ / Ctrl+Num- | Vybere nebo zruší výběr všech zobrazených položek. |
| Num* | Obrátí výběr. |
| Alt+Num+ | Vybere soubory se stejnou příponou jako soubor pod kurzorem. |
| Num/ | Obnoví výběr zapamatovaný pro tuto složku a záložku. |

**Zapamatovat výběr** uchová výběr v paměti pro aktuální složku a záložku. Výběr lze také uložit do textového souboru a načíst do aktuální složky podle jmen položek. Čtyři příkazy kopírují do schránky názvy nebo celé cesty, případně i podrobnosti oddělené tabulátory.

**Porovnat složky (Shift+F2)** v obou panelech označí soubory bez protějšku a novější verze. Pokud mají soubory stejný čas změny a různou velikost, označí obě verze. **Vybrat novější a skrýt shodné soubory** navíc dočasně skryje soubory se stejným názvem, velikostí a časem změny. Opakovaným použitím příkazu soubory znovu zobrazíte. Porovnání zahrnuje soubory přímo v otevřených složkách.

## Hledání, porovnání a synchronizace

**Nástroje → Hledat…** otevře samostatné okno. Vyberte hledání podle celého názvu, jeho části nebo obsahu a podle potřeby upravte výchozí složku. V názvu lze použít masky `*` a `?`. Například `cs*.jpg` najde soubory JPG s názvem začínajícím `cs`, zatímco `*cs*.jpg` hledá `cs` kdekoli v názvu. Pole **Přípona** zúží hledání podle názvu i obsahu, například na `jpg; png`. Výsledky ukazují také datum změny a příponu. Hledání zahrnuje podsložky a v průběhu můžete pracovat v hlavním okně. Hledání přerušíte tlačítkem **Zastavit**. Obsahové hledání čte UTF‑8, UTF‑16 s označením kódování a systémové kódování do 16 MiB na soubor. **F3** otevře textový náhled a při obsahovém hledání označí první výskyt hledaného textu. Další výskyt najdete klávesou Enter v poli hledání. **F4** otevře výsledek v nastaveném editoru. **Přejít k souboru** otevře jeho složku v aktivním panelu a položku označí. Soubory Markdown mají formátovaný náhled a přepínač do zdrojového textu.

**Porovnat obsah souborů** otevře dva označené soubory vedle sebe a zvýrazní rozdíly v textu. Obě strany se posouvají společně. Mezi změnami přejdete tlačítky **Předchozí rozdíl** a **Další rozdíl**. Lze označit dvě položky v aktivním panelu, jednu v každém panelu nebo jediný soubor a dohledat stejně pojmenovaný protějšek. V **Editačním režimu** můžete upravit texty nebo přenést řádek pod kurzorem na odpovídající místo ve druhém souboru. Změny zapisují tlačítka pro uložení jednotlivých stran. Při zavření se dialog zeptá na rozpracované změny. Binární soubory a soubory nad limitem textového náhledu se porovnávají po bajtech.

**Synchronizovat složky** porovná dvě složky zadané v horní části okna. Volby **Podsložky**, **Podle obsahu** a **Ignorovat datum** jsou při otevření zapnuté. Po změně cesty nebo nastavení stiskněte **Porovnat**. Seznam ukáže vlevo i vpravo název, velikost a datum každého souboru a uprostřed stav a naplánovaný směr. Výsledky lze filtrovat na soubory jen vlevo, jen vpravo, shodné nebo odlišné. Dvojklik na odlišný soubor otevře stejné porovnání vedle sebe. Směr kopírování označených souborů zvolíte místní nabídkou nebo tlačítky **Směr doprava** a **Směr doleva**. Bez výběru tlačítka nastaví směr vhodným viditelným řádkům bez plánu. **Provést plán…** zobrazí všechny naplánované kopie včetně položek skrytých filtrem a požádá o potvrzení případných přepsání. Hledání i synchronizace při průchodu přeskakují symbolické odkazy a spojení složek.

## Zobrazení složek

Ve Windows 11 ovládá **Zobrazit → Kompaktní zobrazení (Windows)** stejnou volbu jako **Zobrazit → Kompaktní zobrazení** v Průzkumníku. Oba panely používají moderní seznam se zvolenými rozestupy a DvouPanel změny převezme za běhu. Ve Windows 10 je **Kompaktní zobrazení** volbou DvouPanelu a přepíná oba panely na klasický hustší seznam. **Zobrazit → Zobrazovat skryté položky** platí pro oba panely. Chráněné systémové soubory se řídí nastavením Průzkumníka Windows.

**Zobrazit → Rychlý filtr názvu** (**Ctrl+S**) omezí zobrazené položky v aktuální složce. Zadejte část názvu nebo masku, například `*.txt`. Enter vrátí kurzor do seznamu, Esc filtr vypne. Každá záložka má vlastní filtr a přechod do jiné složky jej zruší.

**Zobrazit → Náhledy SVG…** otevře galerii aktivní složky a zobrazí až 512 souborů. Volba **Zahrnout podsložky** rozšíří procházení do podsložek. Náhledy se načítají na pozadí a **F5** je obnoví. Poklepáním na miniaturu nebo tlačítkem **Přejít k souboru** vyberete soubor v panelu, ze kterého jste galerii otevřeli. Vestavěné vykreslování může vynechat text uvnitř obrázku a některé pokročilé prvky SVG. Pro miniatury SVG přímo ve výpisu Průzkumníka lze použít systémový doplněk. [Doplňky pro Průzkumník v Microsoft PowerToys](https://learn.microsoft.com/en-us/windows/powertoys/file-explorer)

Volba **Pozadí** v galerii mění podklad miniatur na bílý, tmavý nebo šachovnici. Výchozí je bílé pozadí. Vybraná volba se uloží pro další spuštění.

Menu **Zobrazit** změní režim aktivního panelu a uloží volbu pro právě otevřenou složku. **Zobrazit → Uložená zobrazení DvouPanelu…** otevírá editor. Pro libovolnou cestu v něm můžete nastavit velikost ikon, seznam, podrobnosti, dlaždice nebo obsah. Seznam v editoru odpovídá sekci `[FolderViews]` v souboru `DvouPanel.ini`. Pohled Průzkumníka Windows se ukládá odděleně. Bez uložené volby DvouPanelu se použije pohled, který poskytne Windows Shell.

Průzkumník Windows si ukládá stav složky pro konkrétní uživatelský účet. Pokud vlastní zobrazení pro složku chybí, použije šablonu typu složky, například Dokumenty nebo Obrázky. Příkaz **Zobrazit → Možnosti Průzkumníka Windows…** otevře systémový dialog. Na kartě **Zobrazení** můžete nastavit výchozí pohled pro složky stejného typu přes **Použít pro složky**. Tuto akci otevřete přímo z okna Průzkumníka se složkou, jejíž pohled chcete použít jako výchozí. [Jak Windows ukládá stav pohledu](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-iexplorerbrowser-setpropertybag) · [Šablony složek ve Windows](https://learn.microsoft.com/en-us/windows/win32/shell/foldertypeid)

## Nastavení a obnova

V nabídce **Nastavení** můžete přidat právě zobrazenou složku do oblíbených. Dialog **Nastavení…** umožňuje upravit seznam, přepnout obnovu relace, zvolit editor F4, nastavit počet nedávných složek a vybrat umístění souboru nastavení. Aktuální nastavení se zkopíruje na novou cestu. Její umístění se zapíše vedle EXE do `DvouPanel.settings-path`. Výchozí velikost okna při 100% měřítku je 1366 × 768 px. Při vyšším měřítku se ovládací prvky zvětší a okno se při prvním spuštění přizpůsobí dostupné pracovní ploše.

Jazyk rozhraní se přepíná v **Nastavení…** a použije se při příštím spuštění. Automatická volba použije češtinu na českých Windows a angličtinu v ostatních případech.

V části **Vzhled** lze přepnout **Barevný režim** na světlý, tmavý nebo **Podle Windows**. Barva zvýraznění má vlastní volbu. Může se řídit Windows nebo ji můžete vybrat ručně. Automatické volby reagují na změny ve Windows za běhu. Barva zvýrazní rámeček aktivního panelu a text jeho cesty. Neaktivní cesta má běžnou barvu písma. V kontrastním režimu mají přednost systémové barvy.

Ikony v nabídkách i panel nástrojů jsou ve výchozím stavu zapnuté. V části **Vzhled** lze volby **Zobrazovat ikony v nabídkách** a **Zobrazovat panel nástrojů** měnit samostatně. Aktualizace zachová dříve uložené volby.

Tlačítka mají popisky přímo pod ikonami. Po vypnutí volby **Zobrazovat popisky tlačítek** se popisek ukáže při najetí na ikonu. Panel ukazuje stav přepínačů jako **Zobrazovat skryté položky** a **Kompaktní zobrazení**. V dialogu **Přizpůsobit panel nástrojů…** můžete přidávat a odebírat příkazy, přesouvat je nahoru a dolů nebo obnovit výchozí sestavu. Rozložení se uloží po potvrzení nastavení. Příkazy, které se do okna nevejdou, otevřete z tlačítka **Další příkazy**.

Volba **Písmo F3 a porovnání** nastaví společné písmo a velikost pro vestavěný náhled a oba panely porovnání souborů. Tlačítko **Výchozí** obnoví původní nastavení písem.

V **Nastavení… → Externí nástroje…** lze nezávisle vybrat program pro porovnání souborů a synchronizaci složek. Prázdné pole **Program** použije vestavěný nástroj. Externímu programu se předají úplné cesty z levé a pravé strany. Volitelné argumenty mohou obsahovat obě značky `{left}` a `{right}`. Když značky vynecháte, aplikace připojí obě cesty na konec.

Pro WinMerge vyberte `WinMergeU.exe`. Pro porovnání souborů můžete nechat argumenty prázdné, pro porovnání složek včetně podsložek zadejte `/r`. Přenosy potom řídíte v okně WinMerge. Pokud externí porovnání otevřete z vestavěné synchronizace a soubory v něm upravíte, obnovte výsledky tlačítkem **Porovnat**. [Příkazový řádek WinMerge](https://manual.winmerge.org/en/Command_line.html)

Zdrojové texty rozhraní jsou anglicky. Český překlad je součástí programu a jednotlivé položky lze upravit v souboru `lang/cs.lng` vedle EXE. U dalších jazyků se místo chybějícího překladu zobrazí anglický text.

Pro nový překlad zkopírujte šablonu `lang/en.lng` například do `lang/de.lng`. Soubor ponechte v UTF‑8 a na řádku `@name` uveďte zobrazený název jazyka. Anglické klíče před tabulátorem ponechte beze změny. Překládejte texty za tabulátorem a zachovejte zápis speciálních znaků, například `\t` a `\n`. Přidaný jazyk vyberte v **Nastavení…**.

Pokud už máte vlastní překlad pro verzi 0.8.0, vezměte novou šablonu a přeneste do ní své překlady z pravého sloupce. Klíče v prvním sloupci teď odpovídají anglickým zdrojovým textům.

Při ukončení program ukládá do zvoleného souboru nastavení složky a pořadí otevřených záložek, vybrané záložky, aktivní panel, polohu a velikost okna i stav maximalizace. Výchozí soubor je `DvouPanel.ini` vedle EXE. Soubor můžete upravit v UTF-8 při zavřené aplikaci. V sekci `[Favorites]` jsou cesty uvedeny jako `Path1=`, `Path2=` atd. V sekci `[General]` vypne obnovu volba `RestoreSession=0`.

Složky aktivních záložek lze určit i při spuštění. První argument patří levému panelu, druhý pravému.

```powershell
& 'C:\repo\DvouPanel\DvouPanel.exe' 'C:\repo' 'C:\Users\Public'
```

## Jak obálka funguje

Aplikace vytvoří systémový pohled `IExplorerBrowser`, jakmile uživatel přejde na danou záložku. Windows Shell vykresluje seznam souborů, pracuje s výběrem a poskytuje místní nabídky. Obálka zajišťuje hlavní okno, záložky, navigaci a klávesy pro práci mezi panely. [Popis integrace v Microsoft Learn](https://learn.microsoft.com/en-us/windows/win32/shell/developing-with-windows-explorer)

Příkazy F5 a F6 zachytí identifikátory vybraných položek a cíle a předají přenos ve frontě systémové službě `IFileOperation` na pracovním vlákně. Windows řeší vlastní přenos i případné konflikty. [Dokumentace souborových operací](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-ifileoperation)

## Sestavení ze zdrojů

Pro vlastní sestavení použijte jednu z následujících možností v adresáři projektu.

- **LLVM-MinGW x64**. Upravte cestu k nástrojům a spusťte `.\build.ps1 -ToolchainBin 'C:\nastroje\llvm-mingw\bin'`. Pokud je překladač v PATH, stačí `.\build.ps1`.
- **Visual Studio s nástroji C++ a Windows SDK**. V prostředí Developer PowerShell pro x64 spusťte `.\build.ps1`. Dodaná binární verze byla sestavena pomocí LLVM-MinGW.

Skript přeloží soubory ze složky `src` a uloží `DvouPanel.exe` vedle tohoto návodu. Instalační soubor sestavíte z hotového programu příkazem `ISCC.exe .\installer.iss` z Inno Setup. Výsledek najdete v `build\installer`.
