# Compiles src/plugin/aa_screen.h itself (common subset of C and C#) and replays situations from the car against it.
# powershell -File test_screen.ps1 <aa_screen.h> [mutate]   mutate: break one rule on purpose, tests must then fail
param([string]$h, [string]$mutate = '')
$s = [IO.File]::ReadAllText($h)
$s = [regex]::Replace($s, '(?s)/\*.*?\*/', '')
$s = ($s -split "`n" | Where-Object { $_ -notmatch '^\s*#' }) -join "`n"
$s = $s -replace 'volatile ', '' -replace 'const char\*', 'string' -replace 'enum \{ SCR_BACK_MS = 800, SCR_FAILS_MAX = 4, SCR_BOUNCE_MS = 1500, SCR_NOKEY_MS = 10000 \};', 'const int SCR_BACK_MS = 800, SCR_FAILS_MAX = 4, SCR_BOUNCE_MS = 1500, SCR_NOKEY_MS = 10000;' -replace 'enum \{ SCR_GIVE_MAX = 40 \};', 'const int SCR_GIVE_MAX = 40;'
if ($mutate -eq 'pdc') { $s = $s -replace '< 5000', '< 0' }
if ($mutate -eq 'menu') { $s = $s -replace 'if \(active == 0\) return 0;', 'if (active != 9) return 0;' }
if ($mutate -eq 'give') { $s = $s -replace 'else if \(g_give_tries == 1\)', 'else if (g_give_tries == 1) g_give_tries = -1; else if (false)' }
if ($mutate -eq 'giveview') { $s = $s -replace '(static void scr_give_try\(int view\) \{)', '$1 view = 0;' }
if ($mutate -eq 'swallow') { $s = $s -replace 'return scr_back_up\(\) != 0 \? 2 : 1;', 'return scr_back_up() != 0 ? 2 : 0;' }
if ($mutate -eq 'net') { $s = $s -replace 'scr_op_home\(2\);', '' }
if ($mutate -eq 'once') { $s = $s -replace 'g_home_again = 1;', 'g_home_again = 0;' }
if ($mutate -eq 'nokey') { $s = $s -replace 'd < SCR_NOKEY_MS', 'd < 0' }
if ($mutate -eq 'bounce') { $s = $s -replace 'now - g_left_ms < 1000', 'false' -replace 'now - g_main_page_ms < 3000', 'false' }
$code = @"
using System; using System.Collections.Generic;
public static class T {
 static int g_live_disp, g_live_user, g_focus_left, g_aa_polling = 1; static long g_live_disp_ms;
 static long clock = 100000; static int proj = 1, view = 0, home = 0, opens = 0, mains = 0, parks = 0, l1 = 0, viewWas = 0, off = 0, keyhook = 1, shorts = 0, starts = 0;
 static List<string> log = new List<string>();
 static long scr_now() { return clock; }
 static void scr_log(string a, string b) { log.Add(((clock - 100000) / 1000.0).ToString("0.00") + " " + a + b); }
 static void scr_op_project() { if (proj == 0) projBack = 1; }
 static int projBack = 0;
 // whose list is on the screen: 29 AA's, 256 plain BMW, 1 HmiMain's own; refuse: HmiMain refuses {256} so many times
 static int list = 0, refuse = 0, asked = 0;
 static int scr_op_park() { parks++; l1 = 0; if (list == 29) { list = 0; scr_give_begin(view); } return 1; }
 static int scr_op_hmi_list() { asked++; if (refuse > 0) { refuse--; return 4; } list = 256; return 0; }
 static void scr_op_hmi_own() { list = 1; }
 static void scr_op_open_page() { opens++; }
 static void scr_op_main_page() { mains++; g_main_page_ms = clock | 1; pageMain = clock + 200; }
 static void scr_op_home(int how) { home = how; }
 static void scr_log_val(string a, int v) { scr_log(a + "=", v.ToString()); }
 // HmiMain: active application (6: AA's, 15: main menu), and what it does with a BACK it gets
 static int app = 6, knowApp = 1, backs = 0, bounceIn = 0, bounceN = 0, again = 0; static long bounceAt = 0;
 static int scr_op_app() { return knowApp != 0 ? app : -1; }
 static void MainMenu() { app = 15; if (bounceN > 0) { bounceN--; bounceAt = clock + bounceIn; } }
 static void PageBack() { app = 6; scr_page_event(1, view); }
 // one BACK event of the controller as the CIC sends it: the key hook first, then HmiMain's own handling (the page gets it)
 static void Back(int d) {
  if (keyhook != 0) { int r = scr_back_hw(d, g_live_disp != 0 && view == 0 ? 1 : 0); if (r == 2) shorts++; if (r != 0) return; if (d != 0 && g_live_disp == 0) scr_user_key(0); }
  backs++;
  if (app == 6) { if (scr_back_key(d) == 1) shorts++; } else if (d == 0) PageBack();
 }
 static long pageMain = 0;
$s
 // the plugin around it: 100 ms auxiliary thread, 250 ms ticks, camera guard timing
 static void Run(int ms) {
  for (int i = 0; i < ms; i += 50) {
   clock += 50;
   if (pageMain != 0 && clock >= pageMain) { pageMain = 0; scr_page_event(0, view); scr_main_page_event(1); }
   if (clock % 100 == 0) { if (view != 0) g_view_ms = clock | 1; scr_home_watch();
    if (bounceAt != 0 && clock >= bounceAt) { bounceAt = 0; PageBack(); }
    if (home == 1) { home = 0; if (g_live_disp != 0 && view == 0) { int from = scr_op_app(); scr_leave("BACK held", 1); scr_park(); homes++; scr_home_jump(from, 0); scr_page_event(0, view); MainMenu(); } }
    if (home == 2) { home = 0; if (view == 0 && g_live_user == 0 && scr_op_app() != 15) { again++; scr_home_jump(-1, 1); MainMenu(); } } }
   if (clock % 250 == 0) {
    if (projBack != 0) { projBack = 0; proj = 1; }
    int v = 0;
    if (view != 0) { if (viewWas == 0) { viewWas = 1; scr_view_begin(); } if (list == 29 || g_give_plain != 0 || g_give_tries >= 0) { scr_give_cancel(); list = 1; } l1 = 0; off = 0; v = 1; }
    else if (viewWas != 0) { if (++off < 2) v = 1; else { viewWas = 0; scr_view_end(g_view_key); } }
    if (scr_tick(v, proj) != 0) { l1 = 1; if (list != 29) { list = 29; scr_give_cancel(); } }
    scr_give_try(view);
   }
  }
 }
 static int homes = 0, bad = 0, n = 0;
 static int stock = 0;                       // MENU presses HmiMain got: its main menu opens, our page is lost
 static void Menu(int d) { if (scr_menu_key(d, g_live_disp != 0 && view == 0 ? 1 : 0) != 0) return;
  stock++; if (d != 0) { if (view != 0) g_view_key = 1; if (g_live_disp != 0) scr_hard_key(1); scr_page_event(0, view); } }
 static void Leave() { Back(1); Run(950); Back(0); Run(150); }
 static void Start() { log.Clear(); g_parked = 0; g_live_disp = 1; g_live_user = 1; g_focus_left = 0; g_live_disp_ms = clock; g_proj_last = 1; proj = 1; view = viewWas = off = 0; g_hard_key = 0; g_view_key = 0;
  g_back_down = 0; g_back_held = g_back_hook = 0; g_home_ms = g_user_key_ms = 0; g_home_again = g_home_seen = g_ctl_seen = 0; app = 6; knowApp = 1; keyhook = 1; backs = shorts = again = bounceN = 0; bounceAt = 0; home = 0; g_main_page_ms = 0; g_view_ms = 0; g_left_ms = 0; homes = mains = opens = parks = stock = 0; g_menu_held = 0; list = refuse = asked = 0; scr_give_cancel(); Run(5000); }
 static void Ok(bool c, string m) { n++; if (!c) bad++; Console.WriteLine((c ? "PASS " : "FAIL ") + m); if (!c) foreach (string x in log) Console.WriteLine("     " + x); }
 static bool On() { return l1 == 1 && g_live_disp == 1 && g_live_user == 1; }
 static bool Off() { return l1 == 0 && g_live_disp == 0 && g_parked == 1; }
 public static int Main_() {
  Start(); Ok(On(), "AA on screen after the start");
  // the FULL11 car log: page lost first, the view known only later, no key
  Start(); scr_page_event(0, 0); scr_page_event(0, 0); Run(600); view = 1; Run(8000); Ok(l1 == 0, "PDC (page lost 0.6 s earlier): screen is the CIC's"); view = 0; scr_page_event(1, 1); Run(1500); Ok(On(), "   PDC off / out of reverse: AA back by itself");
  Start(); scr_page_event(0, 0); Run(12000); scr_page_event(1, 0); scr_page_event(1, 0); Run(500); Ok(On(), "page lost, view never recognised, page shown again (log 20.7 s -> 35 s): AA back within 0.5 s");
  Start(); view = 1; scr_page_event(0, 1); Run(4000); view = 0; Run(1500); Ok(On() && opens >= 1, "PDC seen at once: AA back, page 210 opened");
  Start(); for (int i = 0; i < 5; i++) { view = 1; Run(2000); view = 0; Run(2000); } Ok(On(), "five times in and out of reverse: AA back");
  Start(); view = 1; Run(300); view = 0; Run(300); view = 1; Run(2000); view = 0; Run(1500); Ok(On(), "quick R-N-R: AA back");
  Start(); view = 1; Run(2000); g_view_key = 1; Run(500); view = 0; Run(3000); Ok(Off(), "MENU or another hard key pressed during PDC: AA stays away");
  // the user left AA, then reverses
  Start(); Leave(); Run(6000); view = 1; Run(5000); view = 0; scr_main_page_event(1); Run(3000); Ok(Off(), "AA left with BACK, then PDC: AA does not come up by itself");
  Start(); Leave(); Run(1000); view = 1; Run(3000); view = 0; Run(3000); Ok(Off(), "BACK held, 1 s later PDC: AA does not come up by itself");
  // MENU and back
  Start(); Leave(); Ok(Off(), "BACK held: AA off the screen, route kept"); scr_page_event(0, 0); scr_page_event(1, 0); Run(5000); Ok(Off() && again == 0, "   late page events do not bring it back");
  scr_page_event(1, 0); Run(250); Ok(On(), "   page 210 opened from the menu: AA within 0.25 s");
  Start(); Leave(); Run(4000); scr_main_page_event(1); Run(250); Ok(On(), "BACK held, Multimedia, Android Auto (plugin page): AA within 0.25 s");
  Start(); scr_hard_key(7); scr_page_event(0, 0); Run(500); Ok(Off() && g_leave_user == 1, "NAV key: BMW navigation, AA hidden, known as the user's choice");
  Start(); Leave(); Run(2000); scr_return("Connect"); Run(250); Ok(On(), "Connect: AA within 0.25 s");
  // BACK, with the key hook (1) and with page events only (0)
  for (int hk = 1; hk >= 0; hk--) {
   string w = hk != 0 ? "hook: " : "page events: ";
   Start(); keyhook = hk; Back(1); Ok(shorts == 0, w + "BACK down: not sent yet"); Run(150); Back(0); Ok(shorts == 1 && On(), "   short BACK is Android Auto's, once, AA stays"); Run(2000); Ok(On() && homes == 0, "   and nothing follows");
   Start(); keyhook = hk; Back(1); Run(3000); Ok(On() && homes == 0, w + "BACK held 3 s: nothing while it is down"); Back(0); Run(200); Ok(homes == 1 && Off() && shorts == 0, "   let go: BMW main menu, nothing sent to Android Auto"); Run(5000); Ok(Off() && app == 15 && homes == 1 && again == 0, "   main menu stays, one jump, no bounce");
   Start(); keyhook = hk; Back(1); Run(20000); Ok(On() && homes == 0, w + "BACK held 20 s: no time limit"); Back(0); Run(3000); Ok(Off() && app == 15, "   let go: BMW main menu stays");
   Start(); keyhook = hk; int good = 0;
   for (int i = 0; i < 5; i++) { Back(1); Run(1000); Back(0); Run(4000); if (Off() && app == 15 && again == 0) good++; app = 6; scr_return("Connect"); Run(1000); }
   Ok(good == 5 && On(), w + "BACK held 1 s and Connect, five times: main menu each time");
   Start(); keyhook = hk; Back(1); Run(400); Back(1); Run(300); Back(1); Run(250); Back(0); Run(200); Ok(homes == 1, w + "repeated key-down events: counted from the first");
   Start(); keyhook = hk; Back(1); view = 1; Run(1500); Back(0); view = 0; Run(2000); Ok(On() && homes == 0, w + "BACK held while PDC comes up: no main menu, AA back after it");
  }
  Start(); Back(1); Run(1000); Back(0); Ok(backs == 0, "hook: HmiMain gets neither the press nor the release");
  Start(); Leave(); Run(2000); Ok(scr_back_key(1) == 2, "BACK while AA is hidden is not ours"); Ok(scr_back_hw(1, 0) == 0 && scr_back_hw(0, 0) == 0, "   the hook passes it on");
  Start(); Leave(); Run(2000); Back(1); Run(100); Back(0); Run(500); Ok(On(), "BACK in the main menu (user, 2 s later): the CIC's page back, AA returns");
  // the safety net
  Start(); bounceIn = 700; bounceN = 1; Leave(); Run(6000); Ok(Off() && app == 15 && homes == 1 && again == 1, "BOUNCE 0.7 s after the jump: main menu once more, AA stays away");
  Start(); knowApp = 0; bounceIn = 700; bounceN = 1; Leave(); Run(6000); Ok(Off() && again == 1 && app == 15, "   the same without the application id");
  Start(); bounceIn = 700; bounceN = 9; Leave(); Run(8000); Ok(Off() && again == 1, "BOUNCE every time: once more only, no loop, AA stays away"); scr_return("Connect"); Run(500); Ok(On(), "   Connect brings AA back");
  Start(); Leave(); Run(200); app = 6; Run(500); Ok(app == 15 && again <= 1 && Off(), "the application changes back without any page event: main menu once more");
  Start(); Leave(); Run(300); scr_user_key(1); app = 6; Run(1000); Ok(again == 0, "the user turns or pushes the controller within 1.5 s: no jump");
  Start(); Leave(); scr_page_event(1, 0); Run(3000); Ok(again == 0 && Off(), "late page event with the main menu up: ignored, no second jump");
  Start(); g_ctl_seen = 1; Leave(); Run(3000); PageBack(); Run(500); Ok(Off(), "AA page after 3 s without any key: AA stays away"); scr_user_key(1); scr_return("key on the AA page"); Run(300); Ok(On(), "   a key there brings it back");
  Start(); Leave(); Run(3000); scr_user_key(1); PageBack(); Run(300); Ok(On(), "AA page after the user pressed a key: AA back");
  Start(); Leave(); Run(700); view = 1; Run(3000); view = 0; Run(3000); Ok(Off() && again == 0, "PDC right after the jump: no second jump over the camera");
  // MENU
  Start(); Menu(1); Run(150); Menu(0); Run(3000); Ok(On() && stock == 0, "MENU with AA on screen: nothing happens, press and release swallowed");
  Start(); Menu(1); Run(1500); Menu(1); Run(1500); Menu(0); Run(3000); Ok(On() && stock == 0, "MENU held 3 s: nothing happens");
  Start(); Leave(); Run(2000); Menu(1); Menu(0); Run(1000); Ok(Off() && stock == 2, "MENU after leaving AA: BMW's");
  Start(); view = 1; Run(2000); Menu(1); Menu(0); Run(500); view = 0; Run(3000); Ok(Off() && stock == 2, "MENU during PDC: BMW's, AA stays away");
  Start(); Menu(1); view = 1; Run(1000); Menu(0); Ok(stock == 0, "MENU pressed in AA, PDC comes up, released: the release is not sent to the CIC"); view = 0; Run(2000); Ok(On(), "   AA back after PDC"); Menu(1); Menu(0); Run(1000); Ok(On() && stock == 0, "   MENU still does nothing");
  Start(); Leave(); Run(2000); Menu(1); scr_return("Connect"); Run(500); Menu(0); Ok(stock == 2, "MENU pressed in a BMW screen, released in AA: the CIC gets both");
  Start(); Menu(1); Menu(0); Leave(); Ok(homes == 1 && Off(), "MENU, then BACK held: BMW main menu");
  // the BMW screen comes back
  Start(); Ok(list == 29, "AA on screen: AA's list"); Leave(); Ok(list == 256 && asked == 1, "BACK held: plain BMW list {256}, not HmiMain's own (black screen)"); Run(5000); Ok(asked == 1, "   asked once when taken"); scr_return("Connect"); Run(500); Ok(On() && list == 29, "   AA again: AA's list");
  Start(); refuse = 3; Leave(); Run(1500); Ok(list == 256 && asked == 4 && g_give_tries < 0, "refused three times (rc 4): asked again until taken");
  Start(); scr_leave("OPTION", 1); refuse = 1; scr_op_main_page(); Run(1500); Ok(list == 256, "OPTION, refused once: BMW list");
  Start(); scr_hard_key(5); scr_page_event(0, 0); Run(500); Ok(list == 256, "RADIO: BMW list");
  Start(); refuse = 1000; Leave(); Run(12000); Ok(list == 1 && asked == 40, "refused for 10 s: HmiMain's own list as the last resort, asking ends");
  Start(); refuse = 1000; Leave(); Run(500); scr_return("Connect"); Run(500); int k = asked; Run(2000); Ok(list == 29 && asked == k, "AA back while still refused: asking stops, AA's list stays");
  Start(); view = 1; Run(2000); Ok(list == 1 && asked == 0, "PDC: HmiMain's own list, never {256} (as before)"); view = 0; Run(1500); Ok(On() && list == 29, "   AA back");
  Start(); scr_page_event(0, 0); Run(600); Ok(list == 256, "page lost before PDC is known: BMW list"); view = 1; Run(500); Ok(list == 1, "   PDC known: HmiMain's own list, with the camera"); view = 0; Run(1500); Ok(On() && list == 29, "   AA back");
  Start(); refuse = 1000; scr_page_event(0, 0); Run(300); view = 1; k = asked; Run(3000); Ok(list == 1 && asked <= k, "still refused as PDC comes up: {256} is not asked over the camera");
  Start(); refuse = 1000; Leave(); view = 1; scr_give_try(view); Ok(list == 1 && g_give_tries < 0, "PDC between two ticks: HmiMain's own list at once");
  // OPTION, Exit
  Start(); scr_leave("OPTION", 1); scr_op_main_page(); Run(5000); Ok(Off(), "OPTION: plugin page stays, AA does not jump back"); scr_return("Connect"); Run(250); Ok(On(), "   Connect: AA back");
  Start(); proj = 0; Run(3500); Ok(Off() && mains == 1, "Exit in Android Auto: plugin page, once"); scr_return("Connect"); Run(500); Ok(On() && proj == 1, "   Connect: AA asked back from the phone and shown"); Run(3000); Ok(On() && mains == 1, "   and stays");
  Console.WriteLine("RESULT: " + (bad == 0 ? "OK" : bad + " FAIL") + " (" + n + ")"); return bad;
 }
}
"@
Add-Type -TypeDefinition $code -Language CSharp -IgnoreWarnings
[T]::Main_() | Out-Null
