// #include "VenomDashboard.h"
// #include "../terminal/src/BrokerCatalog.h"
// #include "Nifty50Symbols.h"
// #include "venom/scanner/venom_scanner.h"

// #include <SDL3/SDL.h>
// #include <imgui.h>
// #include <backends/imgui_impl_sdl3.h>
// #include <backends/imgui_impl_sdlrenderer3.h>

// #include <algorithm>
// #include <atomic>
// #include <array>
// #include <cctype>
// #include <chrono>
// #include <cstdio>
// #include <filesystem>
// #include <fstream>
// #include <limits>
// #include <initializer_list>
// #include <mutex>
// #include <optional>
// #include <set>
// #include <string>
// #include <thread>
// #include <unordered_map>
// #include <unordered_set>
// #include <vector>

// namespace vc::ui {
// namespace {

// struct Quote {
//     double last=0, change=0, changePercent=0, volume=0, bid=0, ask=0;
//     bool valid=false, hasPreviousClose=false;
// };
// std::string key(const Instrument& instrument) { return instrument.cacheKey(); }

// enum class IndexGroup { Broad, Sectoral, Thematic, Strategy };

// IndexGroup indexGroup(std::string name)
// {
//     std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//     const auto has=[&](std::initializer_list<std::string_view> words){
//         return std::any_of(words.begin(),words.end(),[&](auto word){return name.find(word)!=std::string::npos;});
//     };
//     if(has({"MOMENTUM","ALPHA","VALUE","QUALITY","LOW VOLATILITY","HIGH BETA","EQUAL WEIGHT","STRATEGY"}))
//         return IndexGroup::Strategy;
//     if(has({"AUTO","BANK","FINANCIAL","FMCG","PHARMA","HEALTHCARE","HEALTH CARE","IT ","INFORMATION TECHNOLOGY","METAL","ENERGY","OIL & GAS","REALTY","MEDIA","CONSUMER DURABLE","PSU BANK","PRIVATE BANK"}))
//         return IndexGroup::Sectoral;
//     if(has({"ESG","CONSUMPTION","DIGITAL","DEFENCE","DEFENSE","INFRASTRUCTURE","INFRA ","MNC","PSE","CORPORATE GROUP","SHARIAH","MOBILITY","MANUFACTURING","TOURISM"}))
//         return IndexGroup::Thematic;
//     return IndexGroup::Broad;
// }

// void applyDashboardStyle()
// {
//     ImGui::StyleColorsDark();
//     auto& style = ImGui::GetStyle();
//     style.WindowPadding = {0, 0}; style.FramePadding = {12, 8};
//     style.ItemSpacing = {10, 9}; style.WindowRounding = 0;
//     style.ChildRounding = 10; style.FrameRounding = 7;
//     style.PopupRounding = 10; style.ScrollbarRounding = 8;
//     style.WindowBorderSize = 0; style.ChildBorderSize = 1;
//     auto* c = style.Colors;
//     c[ImGuiCol_WindowBg] = {.005f,.005f,.006f,1};
//     c[ImGuiCol_ChildBg] = {.018f,.019f,.022f,1};
//     c[ImGuiCol_PopupBg] = {.035f,.037f,.041f,1};
//     c[ImGuiCol_Border] = {.11f,.12f,.14f,1};
//     c[ImGuiCol_Text] = {.90f,.92f,.96f,1}; c[ImGuiCol_TextDisabled] = {.43f,.49f,.58f,1};
//     c[ImGuiCol_FrameBg] = {.075f,.09f,.12f,1};
//     c[ImGuiCol_FrameBgHovered] = {.10f,.13f,.17f,1};
//     c[ImGuiCol_Button] = {.72f,.74f,.77f,1};
//     c[ImGuiCol_ButtonHovered] = {.88f,.89f,.91f,1};
//     c[ImGuiCol_ButtonActive] = {.60f,.63f,.67f,1};
//     c[ImGuiCol_Header] = {.12f,.15f,.20f,1};
//     c[ImGuiCol_HeaderHovered] = {.16f,.20f,.27f,1};
//     c[ImGuiCol_TableHeaderBg] = {.065f,.08f,.105f,1};
//     c[ImGuiCol_TableRowBg] = {.035f,.044f,.059f,1};
//     c[ImGuiCol_TableRowBgAlt] = {.048f,.058f,.075f,1};
//     c[ImGuiCol_CheckMark] = {.33f,.62f,.98f,1};
// }

// bool menuItem(const char* label, bool active = false, bool enabled = true)
// {
//     if (!enabled) ImGui::BeginDisabled();
//     ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.035f,.04f,.05f,1));
//     if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.86f,.88f,.90f,1));
//     const bool clicked = ImGui::Button(label, ImVec2(0, 38));
//     ImGui::PopStyleColor(); if (active) ImGui::PopStyleColor();
//     if (!enabled) ImGui::EndDisabled();
//     return clicked;
// }

// bool lightButton(const char* label, const ImVec2& size=ImVec2(0,0))
// {
//     ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.035f,.04f,.05f,1));
//     const bool clicked=ImGui::Button(label,size);
//     ImGui::PopStyleColor(); return clicked;
// }

// bool lightSmallButton(const char* label)
// {
//     ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.035f,.04f,.05f,1));
//     const bool clicked=ImGui::SmallButton(label);
//     ImGui::PopStyleColor(); return clicked;
// }

// bool runDashboardImpl(vc::brokers::BrokerManager::Connection& connection,
//                       vc::Instrument& selectedInstrument)
// {
//     if (!SDL_Init(SDL_INIT_VIDEO)) return false;
//     SDL_Window* window = nullptr;
//     SDL_Renderer* renderer = nullptr;
//     if (!SDL_CreateWindowAndRenderer("Venom Candle | Dashboard", 1280, 820,
//                                      SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
//                                      &window, &renderer)) { SDL_Quit(); return false; }
//     SDL_SetWindowMinimumSize(window, 900, 600);
//     IMGUI_CHECKVERSION(); ImGui::CreateContext();
//     ImGui::StyleColorsDark();
//     ImGui::GetIO().IniFilename = nullptr;
//     const char* basePathRaw = SDL_GetBasePath();
//     std::filesystem::path assetRoot = std::filesystem::current_path();
//     if (basePathRaw) {
//         const std::string utf8Path(basePathRaw);
//         const std::u8string nativeUtf8(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size());
//         assetRoot = std::filesystem::path(nativeUtf8);
//     }
//     if (!std::filesystem::exists(assetRoot / "assets" / "appImages" / "venom-candle-64.png"))
//         assetRoot = std::filesystem::path(VENOM_CANDLE_ROOT) / "VenomCandleChartingLib";
//     if (std::filesystem::exists(assetRoot / "fonts" / "Karla-Regular.ttf"))
//         ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontFromFileTTF(
//             (assetRoot / "fonts" / "Karla-Regular.ttf").string().c_str(), 16.0f);
//     ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
//     ImGui_ImplSDLRenderer3_Init(renderer);
//     SDL_Texture* appLogo = vc::terminal::loadPngTexture(renderer,
//         assetRoot / "assets" / "appImages" / "venom-candle-64.png");

//     std::vector<Instrument> instruments;
//     std::atomic<bool> catalogReady{false};
//     std::thread catalogWorker([&] {
//         instruments = connection.adapter().chartInstruments();
//         std::sort(instruments.begin(), instruments.end(), [](const auto& a, const auto& b) {
//             return key(a) < key(b);
//         });
//         instruments.erase(std::unique(instruments.begin(), instruments.end(), [](const auto& a, const auto& b) {
//             return key(a) == key(b);
//         }), instruments.end());
//         catalogReady.store(true, std::memory_order_release);
//     });

//     std::mutex quoteMutex;
//     std::unordered_map<std::string, Quote> quotes;
//     std::unordered_map<std::string, double> openingPrices;
//     struct Subscription { std::size_t index; std::uint64_t generation; };
//     std::unordered_map<std::string, Subscription> subscriptions;
//     std::uint64_t nextGeneration = 1;
//     char search[128]{};
//     std::vector<std::size_t> indexInstruments, popularInstruments, niftyInstruments, nseIndexInstruments;
//     std::vector<std::string> watchlistKeys;
//     int selectedNseGroup = 0, nsePage = 0;
//     bool watchlistLimitReached = false;
//     bool done = false, chosen = false, scannerPage = false;
//     int visibleStart = 0, visibleEnd = 0;
//     const auto brokerLimit = connection.adapter().maxLiveSubscriptions();
//     const int prefetchRows = static_cast<int>(std::clamp<std::size_t>(brokerLimit / 20, 1, 8));
//     bool catalogOrganized = false;
//     vc::scanner::Scanner scanEngine;
//     std::vector<std::string> scannerNames = {"Price above ₹20", "Positive day change", "Top NIFTY 50 gainers"};
//     const auto customScannerDir = std::filesystem::path(VENOM_CANDLE_ROOT) / "Scanner" / "src" / "custom_scanners";
//     std::error_code scannerFsError;
//     for (const auto& entry : std::filesystem::directory_iterator(customScannerDir, scannerFsError)) {
//         if (entry.is_regular_file() && entry.path().extension() == ".cpp") {
//             std::string name = entry.path().stem().string();
//             std::replace(name.begin(), name.end(), '_', ' ');
//             if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
//             scannerNames.push_back(std::move(name));
//         }
//     }
//     int selectedScanner = 0;
//     int selectedUniverse = 0;
//     auto lastScan = std::chrono::steady_clock::time_point{};
//     vc::scanner::ScannerResult liveScanResult;
//     std::unordered_map<std::string, vc::Tick> scannerTicks;
//     std::unordered_map<std::string, std::vector<vc::Tick>> scannerTickHistory;
//     std::unordered_map<std::string, double> scannerPreviousCloses;
//     std::mutex scannerTickMutex;
//     std::vector<std::uint64_t> scannerGenerations;
//     std::uint64_t nextScannerGeneration = 2'000'000;
//     std::atomic<bool> scannerFeedActive{false};
//     bool dashboardFeedPausedForScanner = false;
//     std::mutex scannerOptionsMutex;
//     std::vector<vc::brokers::OptionInstrument> scannerOptionCatalog;
//     std::unordered_map<vc::OptionContractKey, vc::OptionQuoteUpdate, vc::OptionContractKeyHash> scannerOptionQuotes;
//     std::atomic<std::size_t> scannerOptionSubscriptions{0};
//     std::size_t scannerUnderlyingSubscriptions=0;
//     std::size_t scannerGexContractsWithInputs=0, scannerGexLevels=0, scannerFlowReadySymbols=0;

//     auto organizeCatalog = [&] {
//         if (catalogOrganized || !catalogReady.load(std::memory_order_acquire)) return;
//         catalogOrganized = true;
//         const std::array<std::string_view,4> indexPriority = {"NIFTY","BANKNIFTY","FINNIFTY","INDIA VIX"};
//         for (auto desired : indexPriority) {
//             for (std::size_t i=0; i<instruments.size(); ++i) {
//                 std::string symbol=instruments[i].symbol, name=instruments[i].name;
//                 std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                 std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                 const bool matches = desired=="INDIA VIX" ? name.find(desired)!=std::string::npos :
//                     desired=="NIFTY" ? (symbol=="NIFTY" || symbol=="NIFTY 50" || symbol=="NIFTY50" || name=="NIFTY 50") :
//                     desired=="BANKNIFTY" ? (symbol=="BANKNIFTY" || symbol=="NIFTY BANK" || name=="NIFTY BANK") :
//                     symbol==desired;
//                 if(instruments[i].isIndex && matches) { indexInstruments.push_back(i); break; }
//             }
//         }
//         const std::vector<std::string> preferred = {"RELIANCE","HDFCBANK","ICICIBANK","TCS","INFY","SBIN","BHARTIARTL","ITC"};
//         for (const auto& prefix : preferred) {
//             std::optional<std::size_t> fallback;
//             for (std::size_t i=0; i<instruments.size(); ++i) {
//                 std::string symbol = instruments[i].symbol;
//                 std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                 if (!instruments[i].isIndex && symbol.starts_with(prefix)) {
//                     if (instruments[i].exchange == "NSE") { popularInstruments.push_back(i); fallback.reset(); break; }
//                     if (!fallback) fallback = i;
//                 }
//             }
//             if (fallback) popularInstruments.push_back(*fallback);
//         }
//         for (auto member : kNifty50Symbols) {
//             std::optional<std::size_t> fallback;
//             for(std::size_t i=0;i<instruments.size();++i) {
//                 std::string symbol=instruments[i].symbol;
//                 std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                 const std::string memberName(member);
//                 if(instruments[i].exchange=="NSE" && !instruments[i].isIndex &&
//                    (symbol==memberName || symbol==memberName+"-EQ")) { niftyInstruments.push_back(i); fallback.reset(); break; }
//                 if(!fallback && !instruments[i].isIndex && (symbol==memberName || symbol==memberName+"-EQ")) fallback=i;
//             }
//             if(fallback) niftyInstruments.push_back(*fallback);
//         }
//         for(std::size_t i=0;i<instruments.size();++i)
//             if(instruments[i].isIndex && instruments[i].exchange=="NSE") nseIndexInstruments.push_back(i);
//         const auto watchlistPath=assetRoot/"config"/"dashboard_watchlist.txt";
//         if(std::filesystem::exists(watchlistPath)) {
//             std::ifstream input(watchlistPath); std::string value;
//             while(std::getline(input,value) && watchlistKeys.size()<10) if(!value.empty()) watchlistKeys.push_back(value);
//         } else {
//             for(auto index:popularInstruments) watchlistKeys.push_back(key(instruments[index]));
//         }
//     };

//     auto unsubscribeAll = [&] {
//         for (const auto& [symbol, sub] : subscriptions) { (void)symbol; connection.unsubscribe(sub.generation); }
//         subscriptions.clear();
//     };
//     auto stopScannerFeed = [&] {
//         scannerFeedActive.store(false, std::memory_order_release);
//         { std::lock_guard lock(scannerOptionsMutex);
//           for (const auto generation : scannerGenerations) connection.unsubscribe(generation);
//           scannerGenerations.clear(); }
//         connection.clearDataCallbacks();
//         scannerOptionSubscriptions.store(0,std::memory_order_relaxed);
//         scannerUnderlyingSubscriptions=0;
//         scannerFeedActive = false;
//     };
//     auto saveWatchlist = [&] {
//         std::error_code ec; std::filesystem::create_directories(assetRoot/"config",ec);
//         std::ofstream output(assetRoot/"config"/"dashboard_watchlist.txt",std::ios::trunc);
//         for(const auto& item:watchlistKeys) output<<item<<'\n';
//     };
//     auto toggleWatchlist = [&](std::size_t index) {
//         const auto symbolKey=key(instruments[index]);
//         const auto it=std::find(watchlistKeys.begin(),watchlistKeys.end(),symbolKey);
//         if(it==watchlistKeys.end()) {
//             if(watchlistKeys.size()>=10) { watchlistLimitReached=true; return; }
//             watchlistKeys.push_back(symbolKey);
//         } else watchlistKeys.erase(it);
//         saveWatchlist();
//     };
//     auto watchlistIndices = [&] {
//         std::vector<std::size_t> result;
//         for(const auto& symbolKey:watchlistKeys) {
//             const auto it=std::find_if(instruments.begin(),instruments.end(),[&](const auto& instrument){return key(instrument)==symbolKey;});
//             if(it!=instruments.end()) result.push_back(static_cast<std::size_t>(it-instruments.begin()));
//         }
//         return result;
//     };
//     auto sync = [&](const std::vector<std::size_t>& rows, int first, int last) {
//         const int wantedStart = std::max(0, first - prefetchRows);
//         const int wantedEnd = std::min(static_cast<int>(rows.size()), last + prefetchRows);
//         std::unordered_set<std::string> wanted;
//         for (int n = wantedStart; n < wantedEnd; ++n) wanted.insert(key(instruments[rows[static_cast<std::size_t>(n)]]));
//         std::vector<std::string> stale;
//         for (const auto& [symbol, sub] : subscriptions) { (void)sub; if (!wanted.contains(symbol)) stale.push_back(symbol); }
//         for (const auto& symbol : stale) { connection.unsubscribe(subscriptions.at(symbol).generation); subscriptions.erase(symbol); }
//         std::size_t budget = connection.adapter().availableLiveSubscriptionSlots();
//         auto add = [&](int row) {
//             if (budget == 0 || row < 0 || row >= static_cast<int>(rows.size())) return;
//             const auto index = rows[static_cast<std::size_t>(row)];
//             const auto symbol = key(instruments[index]);
//             if (subscriptions.contains(symbol)) return;
//             const auto generation = nextGeneration++;
//             connection.subscribeLive(instruments[index], generation,
//                 [&, symbol](std::uint64_t, vc::Tick tick) {
//                     std::lock_guard lock(quoteMutex);
//                     auto& q = quotes[symbol];
//                     if (!q.valid) openingPrices[symbol] = tick.price;
//                     q.last = tick.price; q.volume += tick.quantity; q.bid = tick.bid; q.ask = tick.ask;
//                     q.hasPreviousClose = tick.previousClose > 0.0;
//                     q.change = q.hasPreviousClose ? tick.price-tick.previousClose : tick.price-openingPrices[symbol];
//                     const double base = q.hasPreviousClose ? tick.previousClose : openingPrices[symbol];
//                     q.changePercent = base>0.0 ? (q.change/base)*100.0 : 0.0; q.valid = true;
//                 });
//             subscriptions.emplace(symbol, Subscription{index, generation}); --budget;
//         };
//         for (int row = first; row < last; ++row) add(row);
//         for (int row = wantedStart; row < wantedEnd; ++row) if (row < first || row >= last) add(row);
//     };

//     while (!done) {
//         SDL_Event event;
//         while (SDL_PollEvent(&event)) {
//             ImGui_ImplSDL3_ProcessEvent(&event);
//             if (event.type == SDL_EVENT_QUIT) done = true;
//         }
//         ImGui_ImplSDLRenderer3_NewFrame(); ImGui_ImplSDL3_NewFrame(); ImGui::NewFrame();
//         applyDashboardStyle();
//         ImGui::SetNextWindowPos(ImGui::GetMainViewport()->WorkPos);
//         ImGui::SetNextWindowSize(ImGui::GetMainViewport()->WorkSize);
//         ImGui::Begin("##dashboard", nullptr, ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
//                      ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings);
//         // Top navigation: compact brand mark, search, and future destinations.
//         ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.008f,.009f,.011f,1));
//         ImGui::BeginChild("##topbar", ImVec2(0,68), false);
//         ImGui::SetCursorPos({24,16});
//         if (appLogo) ImGui::Image((ImTextureID)appLogo, ImVec2(36,36));
//         ImGui::SameLine(0,12); ImGui::SetCursorPosY(20);
//         ImGui::TextColored(ImVec4(.93f,.95f,.98f,1), "VENOM"); ImGui::SameLine(0,4);
//         ImGui::TextColored(ImVec4(.40f,.64f,.98f,1), "CANDLE");
//         ImGui::SameLine(0,28);
//         if (ImGui::Button("##search-icon", ImVec2(42,38))) ImGui::SetKeyboardFocusHere();
//         {
//             const ImVec2 p = ImGui::GetItemRectMin(); auto* dl = ImGui::GetWindowDrawList();
//             dl->AddCircle(ImVec2(p.x+18,p.y+16),6,IM_COL32(190,205,225,255),16,1.8f);
//             dl->AddLine(ImVec2(p.x+22,p.y+21),ImVec2(p.x+28,p.y+27),IM_COL32(190,205,225,255),1.8f);
//         }
//         ImGui::SameLine(0,4); ImGui::SetNextItemWidth(240);
//         const bool enter = ImGui::InputTextWithHint("##symbol-search", "Search symbols...", search, sizeof(search),
//                                                     ImGuiInputTextFlags_EnterReturnsTrue);
//         ImGui::SameLine(0,20); ImGui::SetCursorPosY(15);
//         if (menuItem("Overview", !scannerPage)) scannerPage = false;
//         ImGui::SameLine(0,4); if (menuItem("Scanner", scannerPage)) scannerPage = true;
//         if(scannerPage && !dashboardFeedPausedForScanner) {
//             unsubscribeAll();
//             dashboardFeedPausedForScanner=true;
//         } else if(!scannerPage) dashboardFeedPausedForScanner=false;
//         if (scannerPage && !scannerFeedActive && catalogReady.load(std::memory_order_acquire)) {
//             scannerFeedActive.store(true, std::memory_order_release);
//             // Scanner data has its own broker subscriptions and storage. Release
//             // the overview's subscriptions first so they cannot consume its feed budget.
//             unsubscribeAll();
//             std::vector<vc::Instrument> underlyings;
//             for (auto member : kNifty50Symbols) {
//                 for (const auto& instrument : instruments) {
//                     std::string symbol=instrument.symbol;
//                     std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                     if (instrument.exchange=="NSE" && !instrument.isIndex &&
//                         (symbol==member || symbol==std::string(member)+"-EQ")) { underlyings.push_back(instrument); break; }
//                 }
//             }
//             auto budget=connection.adapter().availableLiveSubscriptionSlots();
//             for (const auto& instrument : underlyings) {
//                 vc::MarketHistoryRequest historyRequest;
//                 historyRequest.instrument=instrument; historyRequest.symbol=instrument.symbol;
//                 historyRequest.timeframe=vc::Timeframe::days(1);
//                 const auto historyKey=key(instrument);
//                 connection.requestHistory(historyRequest,[&,historyKey](std::uint64_t,vc::MarketHistory history) {
//                     if(!scannerFeedActive.load(std::memory_order_acquire) || !history.success || history.candles.empty()) return;
//                     const auto closeIndex=history.candles.size()>1?history.candles.size()-2:history.candles.size()-1;
//                     std::lock_guard lock(scannerTickMutex);
//                     scannerPreviousCloses[historyKey]=history.candles[closeIndex].close;
//                 });
//                 if (!budget) break;
//                 const auto generation=nextScannerGeneration++;
//                 scannerGenerations.push_back(generation);
//                 const auto symbolKey=key(instrument);
//                 connection.subscribeLive(instrument,generation,[&,symbolKey](std::uint64_t,vc::Tick tick) {
//                     std::lock_guard lock(scannerTickMutex);
//                     auto& current=scannerTicks[symbolKey];
//                     if (tick.timestamp>=current.timestamp) current=tick;
//                     auto& history=scannerTickHistory[symbolKey];
//                     history.push_back(tick);
//                     if(history.size()>512) history.erase(history.begin(),history.begin()+128);
//                 });
//                 ++scannerUnderlyingSubscriptions;
//                 --budget;
//             }
//             vc::brokers::BrokerDataCallbacks callbacks;
//             callbacks.optionQuote=[&](const vc::OptionQuoteUpdate& quote) {
//                 std::lock_guard lock(scannerOptionsMutex);
//                 auto& saved=scannerOptionQuotes[quote.contract];
//                 if(quote.timestamp<saved.timestamp) return;
//                 saved.contract=quote.contract; saved.timestamp=quote.timestamp;
//                 if(quote.ltp) saved.ltp=quote.ltp;
//                 if(quote.openInterest) saved.openInterest=quote.openInterest;
//                 if(quote.oiChange) saved.oiChange=quote.oiChange;
//                 if(quote.impliedVolatility) saved.impliedVolatility=quote.impliedVolatility;
//                 if(quote.delta) saved.delta=quote.delta;
//                 if(quote.gamma) saved.gamma=quote.gamma;
//                 if(quote.theta) saved.theta=quote.theta;
//                 if(quote.vega) saved.vega=quote.vega;
//                 if(quote.rho) saved.rho=quote.rho;
//                 if(quote.bid) saved.bid=quote.bid;
//                 if(quote.ask) saved.ask=quote.ask;
//             };
//             connection.setDataCallbacks(std::move(callbacks));
//             connection.adapter().requestOptionInstruments(underlyings,[&,underlyings](std::vector<vc::brokers::OptionInstrument> options) {
//                 if(!scannerFeedActive.load(std::memory_order_acquire)) return;
//                 std::unordered_map<std::string,double> spots;
//                 { std::lock_guard lock(scannerTickMutex);
//                   for(const auto& underlying:underlyings) {
//                       const auto it=scannerTicks.find(key(underlying));
//                       if(it!=scannerTicks.end()) spots[key(underlying)]=it->second.price;
//                   } }
//                 std::unordered_map<std::string,std::vector<double>> listedStrikes;
//                 for(const auto& option:options) listedStrikes[key(option.underlying)].push_back(option.strike);
//                 for(auto& [underlying,strikes]:listedStrikes) {
//                     if(spots.contains(underlying) || strikes.empty()) continue;
//                     std::sort(strikes.begin(),strikes.end());
//                     spots[underlying]=strikes[strikes.size()/2];
//                 }
//                 std::sort(options.begin(),options.end(),[&](const auto& left,const auto& right) {
//                     const auto l=spots.find(key(left.underlying)), r=spots.find(key(right.underlying));
//                     const double ld=l==spots.end()?std::numeric_limits<double>::infinity():std::abs(left.strike-l->second);
//                     const double rd=r==spots.end()?std::numeric_limits<double>::infinity():std::abs(right.strike-r->second);
//                     return ld<rd;
//                 });
//                 { std::lock_guard lock(scannerOptionsMutex); scannerOptionCatalog=options; }
//                 std::unordered_map<std::string,std::size_t> greekRequestsPerUnderlying;
//                 std::set<std::pair<std::string,vc::TimestampNs>> requestedGreekExpiries;
//                 for(const auto& option:options) {
//                     const auto underlyingKey=key(option.underlying);
//                     if(option.underlying.exchange!="NSE" || greekRequestsPerUnderlying[underlyingKey]>=3) continue;
//                     if(requestedGreekExpiries.emplace(underlyingKey,option.expiry).second) {
//                         ++greekRequestsPerUnderlying[underlyingKey];
//                         connection.adapter().requestOptionGreeks(option.underlying,option.expiry);
//                     }
//                 }
//                 auto optionBudget=connection.adapter().availableLiveSubscriptionSlots();
//                 std::unordered_set<std::string> subscribedUnderlyings;
//                 for(const auto& option:options) {
//                     if(!scannerFeedActive.load(std::memory_order_acquire)) break;
//                     if(!optionBudget) break;
//                     const auto underlyingKey=key(option.underlying);
//                     const auto spot=spots.find(underlyingKey);
//                     if(spot==spots.end() || std::abs(option.strike-spot->second)>0.04*spot->second) continue;
//                     if(subscribedUnderlyings.size()>=12 && !subscribedUnderlyings.contains(underlyingKey)) continue;
//                     subscribedUnderlyings.insert(underlyingKey);
//                     const auto generation=nextScannerGeneration++;
//                     { std::lock_guard lock(scannerOptionsMutex); scannerGenerations.push_back(generation); }
//                     connection.subscribeLive(option.instrument,generation,[](std::uint64_t,vc::Tick){});
//                     --optionBudget;
//                     scannerOptionSubscriptions.fetch_add(1,std::memory_order_relaxed);
//                 }
//             });
//         } else if (!scannerPage && scannerFeedActive) {
//             stopScannerFeed();
//         }
//         ImGui::SameLine(0,4); menuItem("News & Analysis", false, false);
//         ImGui::SameLine(0,4); menuItem("Learn", false, false);
//         ImGui::SameLine(ImGui::GetWindowWidth()-190); ImGui::SetCursorPosY(15);
//         if (lightButton("About", ImVec2(66,38))) ImGui::OpenPopup("about-popup");
//         ImGui::SameLine(0,8);
//         if (lightButton("Account", ImVec2(90,38))) ImGui::OpenPopup("account-popup");
//         if (ImGui::BeginPopup("about-popup")) {
//             ImGui::TextColored(ImVec4(.35f,.63f,.98f,1), "VENOM CANDLE");
//             ImGui::Separator(); ImGui::TextWrapped("A focused market workspace for charts, live data and analysis.");
//             ImGui::TextDisabled("Dashboard preview"); ImGui::EndPopup();
//         }
//         if (ImGui::BeginPopup("account-popup")) {
//             ImGui::Text("Connected to %s", connection.adapter().displayName().data());
//             ImGui::Separator();
//             ImGui::Text("Available live slots: %zu", connection.adapter().availableLiveSubscriptionSlots());
//             ImGui::Text("Broker limit: %zu", connection.adapter().maxLiveSubscriptions());
//             ImGui::EndPopup();
//         }
//         ImGui::EndChild(); ImGui::PopStyleColor();

//         ImGui::BeginChild("##page", ImVec2(0,0), false);
//         const bool catalogLoaded = catalogReady.load(std::memory_order_acquire);
//         organizeCatalog();
//         auto quoteFor = [&](std::size_t index) {
//             std::lock_guard lock(quoteMutex); const auto it=quotes.find(key(instruments[index]));
//             return it==quotes.end()?Quote{}:it->second;
//         };
//         if (scannerPage) {
//             ImGui::SetCursorPos({28,22});
//             ImGui::TextColored(ImVec4(.94f,.96f,.99f,1), "Market scanner");
//             ImGui::SameLine(0,18);
//             ImGui::SetNextItemWidth(260);
//             if (ImGui::BeginCombo("##scanner-select", scannerNames[static_cast<std::size_t>(selectedScanner)].c_str())) {
//                 for (int i=0; i<static_cast<int>(scannerNames.size()); ++i)
//                     if (ImGui::Selectable(scannerNames[static_cast<std::size_t>(i)].c_str(), i==selectedScanner)) selectedScanner=i;
//                 ImGui::EndCombo();
//             }
//             ImGui::SameLine(0,10); ImGui::SetNextItemWidth(210);
//             const char* universeName = "NIFTY 50 stocks";
//             if (ImGui::BeginCombo("##scanner-universe", universeName)) {
//                 if (ImGui::Selectable("NIFTY 50 stocks", selectedUniverse==0)) selectedUniverse=0;
//                 ImGui::EndCombo();
//             }
//             ImGui::SameLine(0,12);
//             ImGui::TextColored(catalogLoaded?ImVec4(.24f,.82f,.59f,1):ImVec4(.94f,.66f,.27f,1),
//                                catalogLoaded?"● BROKER FEED":"● LOADING INSTRUMENTS");
//             ImGui::SetCursorPosY(ImGui::GetCursorPosY()+14);
//             ImGui::SetCursorPosX(28);
//             ImGui::TextDisabled("Live results update from the connected broker feed.");
//             bool scannerHasOptionCatalog=false;
//             { std::lock_guard lock(scannerOptionsMutex); scannerHasOptionCatalog=!scannerOptionCatalog.empty(); }

//             std::vector<std::size_t> scanRows;
//             for (auto symbol : kNifty50Symbols) {
//                 for (std::size_t i=0; i<instruments.size(); ++i) {
//                     std::string candidate=instruments[i].symbol;
//                     std::transform(candidate.begin(),candidate.end(),candidate.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
//                     if (instruments[i].exchange=="NSE" && !instruments[i].isIndex &&
//                         (candidate==symbol || candidate==std::string(symbol)+"-EQ")) { scanRows.push_back(i); break; }
//                 }
//             }
//             // These are the scanner's direct broker ticks, never dashboard quotes.
//             std::unordered_map<std::string, vc::Tick> tickSnapshot;
//             std::unordered_map<std::string, std::vector<vc::Tick>> tickHistory;
//             std::unordered_map<std::string,double> previousCloses;
//             { std::lock_guard lock(scannerTickMutex); tickSnapshot=scannerTicks; tickHistory=scannerTickHistory; previousCloses=scannerPreviousCloses; }
//             const auto now=std::chrono::steady_clock::now();
//             if (catalogLoaded && !scanRows.empty() && now-lastScan>=std::chrono::seconds(1)) {
//                 vc::scanner::MarketDataStore market;
//                 vc::scanner::Universe universe(std::string(vc::scanner::kNifty50), {});
//                 std::unordered_map<std::string,vc::scanner::InstrumentId> scanIds;
//                 for (auto index : scanRows) {
//                     const auto& item=instruments[index];
//                     vc::scanner::InstrumentInfo info; info.symbol=item.symbol; info.name=item.name; info.exchange=item.exchange;
//                     info.assetClass=vc::scanner::AssetClass::Equity;
//                     const auto id=market.addInstrument(std::move(info)); universe.add(id);
//                     scanIds[key(item)]=id;
//                     vc::scanner::MarketSnapshot snap;
//                     const auto tick=tickSnapshot.find(key(item));
//                     if(tick!=tickSnapshot.end()) { snap.last=tick->second.price; snap.close=tick->second.price;
//                         const auto previous=previousCloses.find(key(item));
//                         if(previous!=previousCloses.end()) snap.prevClose=previous->second;
//                         snap.bid=tick->second.bid>0?tick->second.bid:vc::scanner::kNaN;
//                         snap.ask=tick->second.ask>0?tick->second.ask:vc::scanner::kNaN;
//                         snap.volume=tick->second.quantity; snap.timestamp=tick->second.timestamp; }
//                     market.setSnapshot(id,snap);
//                 }
//                 std::string expression;
//                 if (selectedScanner==0) expression="filter close > 20";
//                 else if (selectedScanner==1) expression="filter change_pct > 0";
//                 else if (selectedScanner==2) expression="filter close > 0\nrank change_pct\nlimit 10";
//                 if(selectedScanner<3) {
//                     auto definition=vc::scanner::ScannerDefinition::fromText(expression,scanEngine.config(),&scanEngine.indicators());
//                     if(definition) { auto result=scanEngine.run(definition.value(),universe,market); if(result) liveScanResult=std::move(result.value()); }
//                 } else {
//                     vc::scanner::OptionsData options;
//                     std::vector<vc::brokers::OptionInstrument> optionCatalog;
//                     { std::lock_guard lock(scannerOptionsMutex); optionCatalog=scannerOptionCatalog; }
//                     std::unordered_map<std::string,vc::scanner::InstrumentId> underlyingIds;
//                     for(vc::scanner::InstrumentId id=0;id<market.size();++id)
//                         underlyingIds[market.instrument(id).exchange+":"+market.instrument(id).symbol]=id;
//                     std::uint32_t optionId=static_cast<std::uint32_t>(market.size());
//                     std::size_t validGammaOiContracts=0;
//                     for(const auto& option:optionCatalog) {
//                         const auto under=underlyingIds.find(option.underlying.exchange+":"+option.underlying.symbol);
//                         if(under==underlyingIds.end()) continue;
//                         vc::scanner::OptionContract contract; contract.id=optionId++; contract.underlying=under->second;
//                         contract.expiry=option.expiry; contract.strike=option.strike;
//                         contract.right=option.right==vc::OptionRight::Call?vc::scanner::OptionRight::Call:vc::scanner::OptionRight::Put;
//                         const vc::OptionContractKey key{option.underlying.cacheKey(),option.expiry,option.strike,option.right};
//                         { std::lock_guard lock(scannerOptionsMutex); const auto q=scannerOptionQuotes.find(key);
//                           if(q!=scannerOptionQuotes.end()) { const auto& quote=q->second;
//                             if(quote.ltp) contract.ltp=*quote.ltp;
//                             if(quote.openInterest) contract.openInterest=*quote.openInterest;
//                             if(quote.impliedVolatility) contract.iv=*quote.impliedVolatility;
//                             if(quote.gamma) contract.gamma=*quote.gamma;
//                             if(quote.delta) contract.delta=*quote.delta;
//                             if(quote.theta) contract.theta=*quote.theta;
//                             if(quote.vega) contract.vega=*quote.vega;
//                             if(quote.rho) contract.rho=*quote.rho;
//                             if(quote.bid) contract.bid=*quote.bid;
//                             if(quote.ask) contract.ask=*quote.ask;
//                             contract.timestamp=quote.timestamp; } }
//                         if(std::isfinite(contract.gamma) && std::isfinite(contract.openInterest)) ++validGammaOiContracts;
//                         options.addContract(std::move(contract));
//                     }
//                     scannerGexContractsWithInputs=validGammaOiContracts;
//                     vc::scanner::custom_scanners::GexAbsorptionScanner customScanner;
//                     vc::scanner::Universe universe(std::string(vc::scanner::kNifty50),{});
//                     for(vc::scanner::InstrumentId id=0;id<market.size();++id) universe.add(id);
//                     customScanner.refreshGex(universe,market,options);
//                     scannerGexLevels=customScanner.scan(universe,market,vc::scanner::OrderflowAnalyticsEngine{}).gexLevels.size();
//                     vc::scanner::OrderflowAnalyticsEngine orderflow;
//                     for(const auto& [symbolKey,id]:scanIds) {
//                         const auto history=tickHistory.find(symbolKey);
//                         if(history==tickHistory.end()) continue;
//                         const auto begin=history->second.size()>64?history->second.end()-64:history->second.begin();
//                         for(auto it=begin;it!=history->second.end();++it) {
//                             vc::scanner::Trade trade; trade.timestamp=it->timestamp; trade.price=it->price;
//                             trade.quantity=it->quantity; trade.sequence=it->sequence;
//                             trade.side=it->side==vc::TradeSide::Buy?vc::scanner::TradeSide::Buy:
//                                        it->side==vc::TradeSide::Sell?vc::scanner::TradeSide::Sell:vc::scanner::TradeSide::Unknown;
//                             orderflow.ingest(market,id,trade,market.snapshot(id));
//                         }
//                     }
//                     const auto signals=customScanner.scan(universe,market,orderflow);
//                     scannerFlowReadySymbols=0;
//                     for(vc::scanner::InstrumentId id=0;id<market.size();++id)
//                         if(orderflow.latest(id).executions>=8) ++scannerFlowReadySymbols;
//                     liveScanResult={};
//                     for(const auto& signal:signals.signals) {
//                         vc::scanner::InstrumentResult row; row.id=signal.instrument; row.symbol=market.instrument(signal.instrument).symbol; row.matched=true;
//                         row.rankValue=vc::scanner::Value::of(signal.confidence); liveScanResult.rows.push_back(std::move(row));
//                     }
//                     liveScanResult.stats.evaluated=market.size(); liveScanResult.stats.matched=liveScanResult.rows.size();
//                 }
//                 lastScan=now;
//             }
//             ImGui::SetCursorPosX(28); ImGui::TextColored(ImVec4(.91f,.94f,.98f,1),"MATCHED SYMBOLS");
//             ImGui::SameLine(0,12); ImGui::TextDisabled("%zu results  ·  %zu / 50 NIFTY constituents",liveScanResult.stats.matched,scanRows.size());
//             if(selectedScanner>=3) {
//                 std::size_t optionQuoteCount=0, optionCatalogCount=0;
//                 { std::lock_guard lock(scannerOptionsMutex);
//                   optionQuoteCount=scannerOptionQuotes.size(); optionCatalogCount=scannerOptionCatalog.size(); }
//                 const std::size_t liveUnderlyingCount=tickSnapshot.size();
//                 const char* gexStatus="GEX scan is starting.";
//                 if(!catalogLoaded) gexStatus="Waiting for the broker instrument catalog.";
//                 else if(scanRows.empty()) gexStatus="No NIFTY 50 symbols matched the broker instrument catalog.";
//                 else if(!scannerFeedActive.load(std::memory_order_acquire)) gexStatus="Scanner broker feed is paused.";
//                 else if(liveUnderlyingCount==0) gexStatus="No live underlying ticks received yet.";
//                 else if(!scannerHasOptionCatalog) gexStatus="Broker returned no option contracts yet.";
//                 else if(optionQuoteCount==0) gexStatus="Option contracts loaded; waiting for broker option quotes.";
//                 else if(scannerGexContractsWithInputs==0) gexStatus="Option quotes received, but none has both gamma and open interest.";
//                 else if(scannerGexLevels==0) gexStatus="Gamma and open interest received; no usable GEX levels were calculated.";
//                 else if(scannerFlowReadySymbols==0) gexStatus="GEX levels ready; collecting at least 8 underlying trades per symbol.";
//                 else if(liveScanResult.stats.matched==0) gexStatus="Scan ran across live data; no absorption condition matched.";
//                 else gexStatus="Live absorption signals found.";
//                 ImGui::SetCursorPosX(28);
//                 ImGui::TextColored(liveScanResult.stats.matched?ImVec4(.27f,.84f,.59f,1):ImVec4(.72f,.75f,.80f,1),"%s",gexStatus);
//                 ImGui::SetCursorPosX(28);
//                 ImGui::TextDisabled("Underlyings %zu/%zu live (%zu subscribed)  ·  Option contracts %zu  ·  Quotes %zu  ·  Gamma/OI %zu  ·  GEX levels %zu  ·  Flow ready %zu  ·  Option subscriptions %zu",
//                     liveUnderlyingCount,scanRows.size(),scannerUnderlyingSubscriptions,optionCatalogCount,optionQuoteCount,
//                     scannerGexContractsWithInputs,scannerGexLevels,scannerFlowReadySymbols,scannerOptionSubscriptions.load(std::memory_order_relaxed));
//             }
//             ImGui::SetCursorPosY(ImGui::GetCursorPosY()+8); ImGui::SetCursorPosX(28);
//             ImGui::BeginChild("##scanner-results",ImVec2(-28,-1),true);
//             if(ImGui::BeginTable("##scanner-result-table",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_ScrollY|ImGuiTableFlags_SizingStretchProp)) {
//                 ImGui::TableSetupColumn("SYMBOL",ImGuiTableColumnFlags_WidthStretch);
//                 ImGui::TableSetupColumn("LAST PRICE",ImGuiTableColumnFlags_WidthFixed,150);
//                 ImGui::TableSetupColumn("DAY CHANGE",ImGuiTableColumnFlags_WidthFixed,150);
//                 ImGui::TableSetupColumn("TICK QTY",ImGuiTableColumnFlags_WidthFixed,150);
//                 ImGui::TableHeadersRow();
//                 for(const auto& result:liveScanResult.rows) if(result.matched) {
//                     const auto it=std::find_if(scanRows.begin(),scanRows.end(),[&](auto index){return instruments[index].symbol==result.symbol;});
//                     if(it==scanRows.end()) continue;
//                     const auto index=*it; const auto tick=tickSnapshot.find(key(instruments[index]));
//                     ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(result.symbol.c_str());
//                     ImGui::TableSetColumnIndex(1); if(tick!=tickSnapshot.end()) ImGui::Text("%.2f",tick->second.price); else ImGui::TextDisabled("Waiting for quote");
//                     ImGui::TableSetColumnIndex(2);
//                     const auto previous=previousCloses.find(key(instruments[index]));
//                     if(tick!=tickSnapshot.end() && previous!=previousCloses.end() && previous->second>0.0) {
//                         const double dayChange=(tick->second.price/previous->second-1.0)*100.0;
//                         ImGui::TextColored(dayChange>=0?ImVec4(.24f,.82f,.59f,1):ImVec4(.98f,.38f,.42f,1),"%+.2f%%",dayChange);
//                     } else ImGui::TextDisabled("--");
//                     ImGui::TableSetColumnIndex(3); if(tick!=tickSnapshot.end()) ImGui::Text("%.0f",tick->second.quantity); else ImGui::TextDisabled("--");
//                 }
//                 ImGui::EndTable();
//             }
//             if(selectedScanner>=3 && !scannerHasOptionCatalog) ImGui::TextDisabled("Waiting for the broker options catalog and live option quotes...");
//             else if(liveScanResult.stats.evaluated==0) ImGui::TextDisabled(catalogLoaded?"Waiting for live quotes from the broker...":"Loading the broker instrument catalog...");
//             ImGui::EndChild();
//         } else {
//         std::vector<std::size_t> rows;
//         std::string query=search;
//         std::transform(query.begin(),query.end(),query.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
//         std::size_t matchingCount = 0;
//         for (std::size_t i=0;catalogLoaded && !query.empty() && i<instruments.size();++i) {
//             std::string text=key(instruments[i])+" "+instruments[i].name;
//             std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
//             if (query.empty() || text.find(query)!=std::string::npos) {
//                 ++matchingCount;
//                 if (rows.size() < 50) rows.push_back(i);
//             }
//         }
//         if(catalogLoaded && !query.empty() && rows.empty()) sync(rows,0,0);
//         if (!query.empty() && catalogLoaded && enter && !rows.empty()) { selectedInstrument=instruments[rows.front()]; chosen=true; done=true; }
//         ImGui::SetCursorPos({28,22});
//         if (query.empty()) {
//             ImGui::TextColored(ImVec4(.94f,.96f,.99f,1), "Market overview");
//             ImGui::SameLine(0,14);
//             ImGui::TextColored(catalogLoaded?ImVec4(.26f,.82f,.59f,1):ImVec4(.94f,.66f,.27f,1),
//                                catalogLoaded?"● LIVE MARKET":"● CONNECTING TO MARKET");
//             ImGui::SetCursorPosY(ImGui::GetCursorPosY()+4);
//             ImGui::SetCursorPosX(28);
//             ImGui::TextColored(ImVec4(.50f,.57f,.68f,1), "NIFTY 50 movers, your watchlist and market breadth in one view.");
//             std::vector<std::size_t> groupRows;
//             for(auto i:nseIndexInstruments) if(static_cast<int>(indexGroup(instruments[i].name))==selectedNseGroup && groupRows.size()<50) groupRows.push_back(i);
//             const std::size_t pageStart=static_cast<std::size_t>(nsePage*25);
//             std::vector<std::size_t> visibleGroupRows;
//             for(std::size_t n=pageStart;n<std::min(groupRows.size(),pageStart+25);++n) visibleGroupRows.push_back(groupRows[n]);
//             if(nsePage>0 && pageStart>=groupRows.size()) { nsePage=0; visibleGroupRows.assign(groupRows.begin(),groupRows.begin()+static_cast<std::ptrdiff_t>(std::min<std::size_t>(25,groupRows.size()))); }
//             std::vector<std::size_t> overviewRows = indexInstruments;
//             const auto currentWatchlist=watchlistIndices();
//             for(auto i:currentWatchlist) overviewRows.push_back(i);
//             for(auto i:visibleGroupRows) overviewRows.push_back(i);
//             for(auto i:niftyInstruments) overviewRows.push_back(i);
//             std::unordered_set<std::size_t> seenRows;
//             std::erase_if(overviewRows,[&](std::size_t row){return !seenRows.insert(row).second;});
//             if (catalogLoaded && !overviewRows.empty()) sync(overviewRows,0,static_cast<int>(overviewRows.size()));
//             ImGui::BeginChild("##index-ribbon",ImVec2(0,42),true);
//             ImGui::TextColored(ImVec4(.48f,.55f,.65f,1),"INDEX PULSE");
//             for(auto index:indexInstruments) {
//                 const auto& instrument=instruments[index]; const Quote q=quoteFor(index);
//                 ImGui::SameLine(0,22); ImGui::TextColored(ImVec4(.88f,.91f,.95f,1),"%s",instrument.symbol.c_str());
//                 ImGui::SameLine(0,7);
//                 if(q.valid && q.hasPreviousClose) ImGui::TextColored(q.change>=0?ImVec4(.24f,.84f,.58f,1):ImVec4(.98f,.38f,.42f,1),"%.2f  %+.2f%%",q.last,q.changePercent);
//                 else if(q.valid) ImGui::Text("%.2f",q.last);
//                 else ImGui::TextDisabled("feed pending");
//             }
//             ImGui::EndChild(); ImGui::Dummy(ImVec2(0,8));
//             std::vector<std::pair<std::size_t,Quote>> movers;
//             for(auto index:niftyInstruments) { const Quote q=quoteFor(index); if(q.valid && q.hasPreviousClose) movers.emplace_back(index,q); }
//             std::sort(movers.begin(),movers.end(),[](const auto&a,const auto&b){return a.second.changePercent>b.second.changePercent;});
//             const float panelGap=14.0f, panelWidth=(ImGui::GetContentRegionAvail().x-panelGap)/2.0f;
//             ImGui::BeginChild("##watchlist-panel",ImVec2(panelWidth,226),true);
//             ImGui::TextColored(ImVec4(.91f,.94f,.98f,1),"Watchlist");
//             ImGui::SameLine(ImGui::GetWindowWidth()-130); ImGui::TextColored(ImVec4(.45f,.53f,.65f,1),"%zu / 10",currentWatchlist.size());
//             ImGui::Separator();
//             if(ImGui::BeginTable("##watch-table",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)) {
//                 ImGui::TableSetupColumn("SYMBOL",ImGuiTableColumnFlags_WidthStretch);
//                 ImGui::TableSetupColumn("LTP",ImGuiTableColumnFlags_WidthFixed,105);
//                 ImGui::TableSetupColumn("DAY %",ImGuiTableColumnFlags_WidthFixed,85);
//                 ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,34);
//                 ImGui::TableHeadersRow();
//                 for(std::size_t n=0;n<std::min<std::size_t>(10,currentWatchlist.size());++n) {
//                     const auto index=currentWatchlist[n]; const auto& instrument=instruments[index]; const Quote q=quoteFor(index);
//                     ImGui::PushID(static_cast<int>(index)); ImGui::TableNextRow(ImGuiTableRowFlags_None,31); ImGui::TableSetColumnIndex(0);
//                     if(ImGui::Selectable(instrument.symbol.c_str(),false,ImGuiSelectableFlags_SpanAllColumns)) { selectedInstrument=instrument; chosen=true; done=true; }
//                     ImGui::TableSetColumnIndex(1); if(q.valid)ImGui::Text("%.2f",q.last);else ImGui::TextDisabled("--");
//                     ImGui::TableSetColumnIndex(2); if(q.valid&&q.hasPreviousClose)ImGui::TextColored(q.change>=0?ImVec4(.25f,.82f,.56f,1):ImVec4(.98f,.37f,.42f,1),"%+.2f%%",q.changePercent);else ImGui::TextDisabled("--");
//                     ImGui::TableSetColumnIndex(3); if(lightSmallButton("x")){toggleWatchlist(index);}
//                     ImGui::PopID();
//                 }
//                 ImGui::EndTable();
//             }
//             if(currentWatchlist.empty())ImGui::TextDisabled("Search for a symbol and press + to add it here.");
//             if(watchlistLimitReached)ImGui::TextColored(ImVec4(.98f,.65f,.25f,1),"Watchlist limit reached (10 symbols).");
//             ImGui::EndChild(); ImGui::SameLine(0,panelGap);
//             ImGui::BeginChild("##movers-panel",ImVec2(0,226),true);
//             ImGui::TextColored(ImVec4(.91f,.94f,.98f,1),"NIFTY 50 movers");
//             ImGui::SameLine(ImGui::GetWindowWidth()-180); ImGui::TextColored(ImVec4(.45f,.53f,.65f,1),"%zu / %zu live",movers.size(),niftyInstruments.size());
//             ImGui::Separator();
//             const float moverWidth=(ImGui::GetContentRegionAvail().x-10)/2.0f;
//             for(int side=0;side<2;++side) {
//                 if(side)ImGui::SameLine(0,10);
//                 ImGui::BeginChild(side?"##losers":"##gainers",ImVec2(moverWidth,164),true);
//                 ImGui::TextColored(side?ImVec4(.98f,.39f,.43f,1):ImVec4(.25f,.84f,.58f,1),side?"TOP LOSERS":"TOP GAINERS");
//                 for(std::size_t n=0;n<std::min<std::size_t>(5,movers.size());++n) {
//                     const auto& entry=side?movers[movers.size()-1-n]:movers[n];
//                     const auto& instrument=instruments[entry.first]; const Quote& q=entry.second;
//                     if((side==0&&q.changePercent<0)||(side==1&&q.changePercent>=0))continue;
//                     ImGui::PushID(static_cast<int>(entry.first));
//                     if(ImGui::Selectable(instrument.symbol.c_str(),false,ImGuiSelectableFlags_None,ImVec2(0,29))) { selectedInstrument=instrument; chosen=true; done=true; }
//                     ImGui::SameLine(ImGui::GetWindowWidth()-82); ImGui::TextColored(side?ImVec4(.98f,.39f,.43f,1):ImVec4(.25f,.84f,.58f,1),"%+.2f%%",q.changePercent);
//                     ImGui::PopID();
//                 }
//                 ImGui::EndChild();
//             }
//             if(movers.empty())ImGui::TextDisabled("Waiting for day-change quotes from the broker.");
//             ImGui::EndChild();
//             ImGui::Dummy(ImVec2(0,14));
//             ImGui::TextColored(ImVec4(.91f,.94f,.98f,1),"NSE market heatmap");
//             ImGui::SameLine(0,10); ImGui::TextColored(ImVec4(.45f,.53f,.65f,1),"Live index performance by market group");
//             ImGui::BeginChild("##nse-heatmap",ImVec2(0,348),true);
//             ImGui::BeginChild("##index-groups",ImVec2(196,0),true);
//             const char* groupNames[]={"Broad Market","Sectoral","Thematic","Strategy"};
//             for(int group=0;group<4;++group) {
//                 const auto count=std::count_if(nseIndexInstruments.begin(),nseIndexInstruments.end(),[&](auto i){return static_cast<int>(indexGroup(instruments[i].name))==group;});
//                 const std::string label=std::string(groupNames[group])+"  ("+std::to_string(count)+")";
//                 if(lightButton(label.c_str(),ImVec2(-1,39))) { selectedNseGroup=group; nsePage=0; }
//                 if(group==selectedNseGroup) {
//                     const auto a=ImGui::GetItemRectMin(), b=ImGui::GetItemRectMax();
//                     ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x,a.y),ImVec2(a.x+3,b.y),IM_COL32(65,150,245,255));
//                 }
//             }
//             ImGui::EndChild(); ImGui::SameLine(0,12);
//             ImGui::BeginChild("##index-tiles",ImVec2(0,0),false);
//             ImGui::TextColored(ImVec4(.50f,.57f,.67f,1),"%s indices  |  %zu shown",groupNames[selectedNseGroup],visibleGroupRows.size());
//             const int pageCount=static_cast<int>((groupRows.size()+24)/25);
//             if(pageCount>1) {
//                 ImGui::SameLine(ImGui::GetWindowWidth()-190);
//                 if(lightButton("< Prev",ImVec2(72,27)))nsePage=std::max(0,nsePage-1);
//                 ImGui::SameLine(0,6); ImGui::TextDisabled("%d / %d",nsePage+1,pageCount); ImGui::SameLine(0,6);
//                 if(lightButton("Next >",ImVec2(72,27)))nsePage=std::min(pageCount-1,nsePage+1);
//             }
//             ImGui::Separator();
//             const float gap=8.0f; const float avail=ImGui::GetContentRegionAvail().x;
//             const int columns=std::clamp(static_cast<int>((avail+gap)/(170.0f+gap)),2,6);
//             const float tileWidth=(avail-gap*(columns-1))/columns;
//             for(std::size_t n=0;n<visibleGroupRows.size();++n) {
//                 if(n>0 && n%static_cast<std::size_t>(columns)!=0)ImGui::SameLine(0,gap);
//                 const auto index=visibleGroupRows[n]; const auto& instrument=instruments[index]; const Quote q=quoteFor(index);
//                 const float magnitude=q.valid&&q.hasPreviousClose?std::clamp(std::abs(static_cast<float>(q.changePercent))/2.5f,0.0f,1.0f):0.0f;
//                 ImVec4 tile(.10f,.11f,.13f,1.0f);
//                 if(q.valid&&q.hasPreviousClose&&q.changePercent>.02) tile=ImVec4(.025f,.22f+.50f*magnitude,.09f+.05f*magnitude,1.0f);
//                 else if(q.valid&&q.hasPreviousClose&&q.changePercent<-.02) tile=ImVec4(.24f+.55f*magnitude,.035f,.045f+.035f*magnitude,1.0f);
//                 ImGui::PushID(static_cast<int>(index));
//                 ImGui::PushStyleColor(ImGuiCol_Button,tile);
//                 ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(std::min(tile.x+.08f,1.0f),std::min(tile.y+.08f,1.0f),std::min(tile.z+.08f,1.0f),1));
//                 ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.97f,.98f,.99f,1));
//                 std::string title=instrument.name;
//                 if(title.size()>22)title=title.substr(0,20)+"..";
//                 char value[64]{};
//                 if(q.valid&&q.hasPreviousClose)std::snprintf(value,sizeof(value),"%.2f   %+.2f%%",q.last,q.changePercent);
//                 else if(q.valid)std::snprintf(value,sizeof(value),"%.2f   live",q.last);
//                 else std::snprintf(value,sizeof(value),"Waiting for quote");
//                 if(ImGui::Button((title+"\n"+value).c_str(),ImVec2(tileWidth,64))) { selectedInstrument=instrument; chosen=true; done=true; }
//                 if(ImGui::BeginPopupContextItem("##index-context")) { if(ImGui::MenuItem("Add to watchlist"))toggleWatchlist(index); ImGui::EndPopup(); }
//                 ImGui::PopStyleColor(3); ImGui::PopID();
//             }
//             if(visibleGroupRows.empty())ImGui::TextDisabled(catalogLoaded?"No NSE indices in this group were found in the broker catalog.":"Loading the broker index catalog...");
//             ImGui::EndChild(); ImGui::EndChild();
//         } else {
//             ImGui::TextColored(ImVec4(.94f,.96f,.99f,1),"Search results");
//             ImGui::SameLine(0,12); ImGui::TextColored(ImVec4(.48f,.56f,.67f,1),"Showing up to 50 matching instruments");
//             ImGui::SetCursorPosY(ImGui::GetCursorPosY()+12);
//             if (!catalogLoaded) ImGui::TextDisabled("Loading the instrument catalog...");
//             else if (rows.empty()) ImGui::TextDisabled("No matching instruments. Try a symbol, company name, or exchange.");
//             else {
//                 ImGui::TextDisabled("%zu shown  ·  %zu matches",rows.size(),matchingCount);
//                 ImGui::BeginChild("##search-results",ImVec2(0,-1),true);
//                 if (ImGui::BeginTable("##market-table",6,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|
//                                        ImGuiTableFlags_ScrollY|ImGuiTableFlags_SizingStretchProp)) {
//                     ImGui::TableSetupColumn("INSTRUMENT",ImGuiTableColumnFlags_WidthStretch);
//                     ImGui::TableSetupColumn("EXCHANGE",ImGuiTableColumnFlags_WidthFixed,90);
//                     ImGui::TableSetupColumn("LAST",ImGuiTableColumnFlags_WidthFixed,130);
//                     ImGui::TableSetupColumn("CHANGE",ImGuiTableColumnFlags_WidthFixed,130);
//                     ImGui::TableSetupColumn("BID / ASK",ImGuiTableColumnFlags_WidthFixed,160);
//                     ImGui::TableSetupColumn("WATCHLIST",ImGuiTableColumnFlags_WidthFixed,90);
//                     ImGui::TableHeadersRow(); ImGuiListClipper clip; clip.Begin(static_cast<int>(rows.size()),38.0f);
//                     while(clip.Step()) {
//                         visibleStart=clip.DisplayStart; visibleEnd=clip.DisplayEnd; sync(rows,visibleStart,visibleEnd);
//                         for(int r=clip.DisplayStart;r<clip.DisplayEnd;++r) {
//                             const auto& instrument=instruments[rows[static_cast<std::size_t>(r)]]; const Quote q=quoteFor(rows[static_cast<std::size_t>(r)]);
//                             ImGui::PushID(static_cast<int>(rows[static_cast<std::size_t>(r)])); ImGui::TableNextRow(ImGuiTableRowFlags_None,36);
//                             ImGui::TableSetColumnIndex(0);
//                             if(ImGui::Selectable((instrument.name+"  |  "+instrument.symbol).c_str(),false,ImGuiSelectableFlags_SpanAllColumns)) {
//                                 selectedInstrument=instrument; chosen=true; done=true;
//                             }
//                             ImGui::TableSetColumnIndex(1); ImGui::TextColored(ImVec4(.53f,.60f,.70f,1),"%s",instrument.exchange.c_str());
//                             ImGui::TableSetColumnIndex(2); if(q.valid)ImGui::Text("%.2f",q.last);else ImGui::TextDisabled("--");
//                             ImGui::TableSetColumnIndex(3); if(q.valid)ImGui::TextColored(q.change>=0?ImVec4(.24f,.78f,.55f,1):ImVec4(.96f,.35f,.40f,1),q.hasPreviousClose?"%+.2f%%":"%+.2f",q.hasPreviousClose?q.changePercent:q.change);else ImGui::TextDisabled("--");
//                             ImGui::TableSetColumnIndex(4); if(q.valid)ImGui::Text("%.2f / %.2f",q.bid,q.ask);else ImGui::TextDisabled("--");
//                             ImGui::TableSetColumnIndex(5);
//                             const bool watched=std::find(watchlistKeys.begin(),watchlistKeys.end(),key(instrument))!=watchlistKeys.end();
//                             if(lightSmallButton(watched?"Added":"+"))toggleWatchlist(rows[static_cast<std::size_t>(r)]);
//                             ImGui::PopID();
//                         }
//                     }
//                     sync(rows,visibleStart,visibleEnd); ImGui::EndTable();
//                 }
//                 ImGui::EndChild();
//             }
//         }
//         }
//         ImGui::EndChild(); ImGui::End();
//         ImGui::Render(); SDL_SetRenderDrawColor(renderer,0,0,0,255); SDL_RenderClear(renderer);
//         ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer); SDL_RenderPresent(renderer);
//     }
//     unsubscribeAll();
//     stopScannerFeed();
//     catalogWorker.join();
//     if (appLogo) SDL_DestroyTexture(appLogo);
//     ImGui_ImplSDLRenderer3_Shutdown(); ImGui_ImplSDL3_Shutdown(); ImGui::DestroyContext();
//     SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window);
//     if (!chosen) SDL_Quit();
//     return chosen;
// }

// } // namespace

// bool runDashboard(vc::brokers::BrokerManager::Connection& connection, vc::Instrument& selectedInstrument)
// { return runDashboardImpl(connection, selectedInstrument); }

// } // namespace vc::ui













#include "VenomDashboard.h"
#include "OrderFlowPanel.h"
#include "../terminal/src/BrokerCatalog.h"
#include "../VenomCandleChartingLib/src/data/Candle.h"
#include "Nifty50Symbols.h"
#include "venom/scanner/venom_scanner.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <png.h>

namespace vc::ui {
namespace {

bool containsIgnoreCase(std::string_view text, std::string_view query) {
    if (query.size() > text.size()) return false;
    for (std::size_t start = 0; start + query.size() <= text.size(); ++start) {
        std::size_t n = 0;
        for (; n < query.size(); ++n) {
            const auto a = static_cast<unsigned char>(text[start + n]);
            const auto b = static_cast<unsigned char>(query[n]);
            if (std::tolower(a) != std::tolower(b)) break;
        }
        if (n == query.size()) return true;
    }
    return false;
}

struct Quote {
    double last=0, change=0, changePercent=0, volume=0, bid=0, ask=0;
    bool valid=false, hasPreviousClose=false;
};
std::string key(const Instrument& instrument) { return instrument.cacheKey(); }

enum class IndexGroup { Broad, Sectoral, Thematic, Strategy, Unknown };

std::string upper(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return value;
}

enum class SearchCategory { All, Stocks, Futures, Options, Commodity };

SearchCategory searchCategory(const Instrument& instrument)
{
    const auto symbol = upper(instrument.symbol);
    if (symbol.ends_with("CE") || symbol.ends_with("PE")) return SearchCategory::Options;
    if (upper(instrument.exchange).find("MCX") != std::string::npos || symbol.starts_with("MCX:"))
        return SearchCategory::Commodity;
    if (symbol.ends_with("FUT")) return SearchCategory::Futures;
    return SearchCategory::Stocks;
}

std::string normalizedIndexSymbol(const Instrument& instrument)
{
    std::string symbol = upper(instrument.symbol);
    if (const auto colon = symbol.find(':'); colon != std::string::npos)
        symbol.erase(0, colon + 1);
    constexpr std::string_view suffixes[] = {"-INDEX", "-EQ", "-BE", "-BZ", "-SM", "-ST"};
    for (const auto suffix : suffixes) {
        if (symbol.size() > suffix.size() && symbol.ends_with(suffix)) {
            symbol.resize(symbol.size() - suffix.size());
            break;
        }
    }
    return symbol;
}

bool matchesDashboardIndex(const Instrument& instrument, std::string_view wanted)
{
    const std::string symbol = normalizedIndexSymbol(instrument);
    const std::string name = upper(instrument.name);
    std::string compactName;
    compactName.reserve(name.size());
    for (const char ch : name)
        if (ch != ' ' && ch != '\t' && ch != '-' && ch != '_') compactName.push_back(ch);

    if (wanted == "NIFTY" || wanted == "NIFTY 50")
        return symbol == "NIFTY" || symbol == "NIFTY50" ||
               name.find("NIFTY 50") != std::string::npos || compactName.find("NIFTY50") != std::string::npos;
    if (wanted == "BANKNIFTY" || wanted == "NIFTY BANK")
        return symbol == "BANKNIFTY" || symbol == "NIFTYBANK" ||
               name.find("NIFTY BANK") != std::string::npos || compactName.find("NIFTYBANK") != std::string::npos;
    if (wanted == "FINNIFTY")
        return symbol == "FINNIFTY" || symbol == "NIFTYFIN" ||
               name.find("FINNIFTY") != std::string::npos ||
               name.find("FINANCIAL SERVICES") != std::string::npos ||
               name.find("FIN SERVICE") != std::string::npos ||
               compactName.find("FINANCIALSERVICES") != std::string::npos;
    if (wanted == "INDIA VIX")
        return symbol == "INDIAVIX" || name.find("INDIA VIX") != std::string::npos ||
               compactName.find("INDIAVIX") != std::string::npos;
    return symbol == wanted || name == wanted;
}

IndexGroup indexGroup(const Instrument& instrument)
{
    const std::string n = upper(instrument.name);
    const std::string s = upper(instrument.symbol);
    const auto is = [&](std::initializer_list<std::string_view> names) {
        return std::find(names.begin(), names.end(), n) != names.end() ||
               std::find(names.begin(), names.end(), s) != names.end();
    };
    if (matchesDashboardIndex(instrument, "NIFTY 50") ||
        is({"NIFTY 100","NIFTY100","NIFTY 200","NIFTY200",
            "NIFTY 500","NIFTY500","NIFTY MIDCAP 50","NIFTY MIDCAP 100",
            "NIFTY MIDCAP 150","NIFTY SMALLCAP 50","NIFTY SMALLCAP 100",
            "NIFTY SMALLCAP 250","NIFTY NEXT 50","NIFTY NEXT50","NIFTY LARGEMIDCAP 250"}))
        return IndexGroup::Broad;
    if (matchesDashboardIndex(instrument, "NIFTY BANK") ||
        matchesDashboardIndex(instrument, "FINNIFTY") ||
        is({"NIFTY FINANCIAL SERVICES",
            "NIFTY IT","NIFTY AUTO","NIFTY PHARMA","NIFTY FMCG","NIFTY METAL",
            "NIFTY REALTY","NIFTY MEDIA","NIFTY ENERGY","NIFTY PSU BANK",
            "NIFTY PRIVATE BANK","NIFTY HEALTHCARE INDEX","NIFTY CONSUMER DURABLES",
            "NIFTY OIL & GAS","NIFTY MIDSMALL FINANCIAL SERVICES","NIFTY MIDSMALL HEALTHCARE"}))
        return IndexGroup::Sectoral;
    if (is({"NIFTY INDIA DEFENCE","NIFTY INDIA DIGITAL","NIFTY INDIA TOURISM",
            "NIFTY INDIA INFRASTRUCTURE","NIFTY INDIA MANUFACTURING","NIFTY INDIA CONSUMPTION",
            "NIFTY MNC","NIFTY PSE","NIFTY CPSE","NIFTY ESG","NIFTY MOBILITY",
            "NIFTY INDIA CORPORATE GROUP","NIFTY HOUSING"}))
        return IndexGroup::Thematic;
    if (is({"NIFTY ALPHA 50","NIFTY ALPHA 50","NIFTY 200 MOMENTUM 30",
            "NIFTY 100 LOW VOLATILITY 30","NIFTY 50 VALUE 20","NIFTY QUALITY 30",
            "NIFTY 50 EQUAL WEIGHT","NIFTY 100 EQUAL WEIGHT","NIFTY HIGH BETA 50",
            "NIFTY ALPHA LOW VOLATILITY 30","NIFTY ALPHA QUALITY LOW VOLATILITY 30"}))
        return IndexGroup::Strategy;
    return IndexGroup::Unknown;
}

const std::array<std::pair<std::string_view, std::array<std::string_view, 18>>, 14> kSectorConstituents{{
    {"NIFTY BANK", {"HDFCBANK","ICICIBANK","SBIN","AXISBANK","KOTAKBANK","INDUSINDBK","BANKBARODA","PNB","IDFCFIRSTB","FEDERALBNK","AUBANK","BANDHANBNK"}},
    {"NIFTY IT", {"TCS","INFY","HCLTECH","WIPRO","TECHM","LTIM","MPHASIS","PERSISTENT","COFORGE","OFSS"}},
    {"NIFTY AUTO", {"MARUTI","M&M","TATAMOTORS","BAJAJ-AUTO","HEROMOTOCO","EICHERMOT","TVSMOTOR","ASHOKLEY","BHARATFORG","BOSCHLTD","MOTHERSON","TIINDIA"}},
    {"NIFTY PHARMA", {"SUNPHARMA","DRREDDY","CIPLA","DIVISLAB","APOLLOHOSP","LUPIN","AUROPHARMA","ZYDUSLIFE","TORNTPHARM","ALKEM","LAURUSLABS","BIOCON"}},
    {"NIFTY FMCG", {"HINDUNILVR","ITC","NESTLEIND","BRITANNIA","TATACONSUM","GODREJCP","DABUR","MARICO","COLPAL","VBL","UNITDSPR","EMAMILTD"}},
    {"NIFTY METAL", {"TATASTEEL","HINDALCO","JSWSTEEL","COALINDIA","VEDL","JINDALSTEL","NMDC","SAIL","NATIONALUM","HINDZINC"}},
    {"NIFTY ENERGY", {"RELIANCE","ONGC","NTPC","POWERGRID","BPCL","IOC","GAIL","ADANIGREEN","TATAPOWER","ADANIPOWER","NHPC","PETRONET"}},
    {"NIFTY REALTY", {"DLF","GODREJPROP","PRESTIGE","OBEROIRLTY","PHOENIXLTD","LODHA","BRIGADE","SOBHA","MAHLIFE","NCC","NBCC","RAYMOND"}},
    {"NIFTY FINANCIAL SERVICES", {"HDFCBANK","ICICIBANK","SBIN","AXISBANK","KOTAKBANK","BAJFINANCE","BAJAJFINSV","SHRIRAMFIN","CHOLAFIN","SBILIFE","HDFCLIFE","ICICIPRULI","MUTHOOTFIN","PFC","RECLTD"}},
    {"NIFTY PSU BANK", {"SBIN","BANKBARODA","PNB","CANBK","UNIONBANK","INDIANB","BANKINDIA","MAHABANK","CENTRALBK","IOB","UCOBANK","PSB"}},
    {"NIFTY PRIVATE BANK", {"HDFCBANK","ICICIBANK","AXISBANK","KOTAKBANK","INDUSINDBK","FEDERALBNK","IDFCFIRSTB","BANDHANBNK","YESBANK","RBLBANK","KARURVYSYA","CITYUNIONBNK"}},
    {"NIFTY HEALTHCARE INDEX", {"SUNPHARMA","DRREDDY","CIPLA","DIVISLAB","APOLLOHOSP","MAXHEALTH","FORTIS","LUPIN","AUROPHARMA","ZYDUSLIFE","TORNTPHARM","ALKEM","BIOCON","LALPATHLAB","METROPOLIS"}},
    {"NIFTY OIL & GAS", {"RELIANCE","ONGC","BPCL","IOC","GAIL","HINDPETRO","PETRONET","OIL","IGL","MGL","GUJGASLTD","ATGL"}},
    {"NIFTY CONSUMER DURABLES", {"TITAN","HAVELLS","VOLTAS","DIXON","WHIRLPOOL","BLUESTARCO","CROMPTON","KAYNES","AMBER","VGUARD","BATAINDIA","RAJESHEXPO"}}
}};

void drawSparkline(const std::vector<double>& values, const ImVec2& size, ImU32 color)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##sparkline", size);
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(p.x, p.y + size.y - 1), ImVec2(p.x + size.x, p.y + size.y - 1),
                IM_COL32(65, 75, 90, 90), 1.0f);
    if (values.size() < 2) return;
    const auto mm = std::minmax_element(values.begin(), values.end());
    const double lo = *mm.first, hi = *mm.second;
    const double range = std::max(hi - lo, std::max(std::abs(hi) * 1e-6, 1e-6));
    for (std::size_t i = 1; i < values.size(); ++i) {
        const float x0 = p.x + size.x * static_cast<float>(i - 1) / static_cast<float>(values.size() - 1);
        const float x1 = p.x + size.x * static_cast<float>(i) / static_cast<float>(values.size() - 1);
        const float y0 = p.y + size.y - 3.0f - static_cast<float>((values[i-1] - lo) / range) * (size.y - 6.0f);
        const float y1 = p.y + size.y - 3.0f - static_cast<float>((values[i] - lo) / range) * (size.y - 6.0f);
        dl->AddLine(ImVec2(x0,y0), ImVec2(x1,y1), color, 1.7f);
    }
    const float lx = p.x + size.x;
    const float ly = p.y + size.y - 3.0f - static_cast<float>((values.back() - lo) / range) * (size.y - 6.0f);
    dl->AddCircleFilled(ImVec2(lx,ly), 2.5f, color);
}

void drawLiveChart(const std::vector<double>& values, const ImVec2& size, ImU32 color)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##live-chart", size);
    auto* dl = ImGui::GetWindowDrawList();
    for (int i=1;i<4;++i) {
        const float y=p.y+size.y*static_cast<float>(i)/4.0f;
        dl->AddLine(ImVec2(p.x,y),ImVec2(p.x+size.x,y),IM_COL32(65,76,91,65),1.0f);
    }
    for (int i=1;i<6;++i) {
        const float x=p.x+size.x*static_cast<float>(i)/6.0f;
        dl->AddLine(ImVec2(x,p.y),ImVec2(x,p.y+size.y),IM_COL32(65,76,91,42),1.0f);
    }
    if (values.size()<2) return;
    const auto mm=std::minmax_element(values.begin(),values.end());
    const double lo=*mm.first, hi=*mm.second;
    const double range=std::max(hi-lo,std::max(std::abs(hi)*1e-6,1e-6));
    ImVec2 last{};
    for(std::size_t i=0;i<values.size();++i) {
        const float x=p.x+size.x*static_cast<float>(i)/static_cast<float>(values.size()-1);
        const float y=p.y+size.y-4.0f-static_cast<float>((values[i]-lo)/range)*(size.y-8.0f);
        if(i) dl->AddLine(last,ImVec2(x,y),color,2.0f);
        last=ImVec2(x,y);
    }
    dl->AddCircleFilled(last,3.5f,color);
}

void applyDashboardStyle()
{
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowPadding = {0, 0}; style.FramePadding = {10, 6};
    style.ItemSpacing = {8, 7}; style.WindowRounding = 0;
    style.ChildRounding = 5; style.FrameRounding = 4;
    style.PopupRounding = 10; style.ScrollbarRounding = 8;
    style.WindowBorderSize = 0; style.ChildBorderSize = 1;
    auto* c = style.Colors;
    c[ImGuiCol_WindowBg] = {.005f,.005f,.006f,1};
    c[ImGuiCol_ChildBg] = {.018f,.019f,.022f,1};
    c[ImGuiCol_PopupBg] = {.035f,.037f,.041f,1};
    c[ImGuiCol_Border] = {.11f,.12f,.14f,1};
    c[ImGuiCol_Text] = {.90f,.92f,.96f,1}; c[ImGuiCol_TextDisabled] = {.43f,.49f,.58f,1};
    c[ImGuiCol_FrameBg] = {.055f,.052f,.057f,1};
    c[ImGuiCol_FrameBgHovered] = {.11f,.075f,.08f,1};
    c[ImGuiCol_Button] = {.16f,.075f,.085f,1};
    c[ImGuiCol_ButtonHovered] = {.27f,.09f,.105f,1};
    c[ImGuiCol_ButtonActive] = {.34f,.10f,.12f,1};
    c[ImGuiCol_Header] = {.13f,.065f,.075f,1};
    c[ImGuiCol_HeaderHovered] = {.23f,.085f,.10f,1};
    c[ImGuiCol_TableHeaderBg] = {.055f,.05f,.055f,1};
    c[ImGuiCol_TableRowBg] = {.025f,.024f,.028f,1};
    c[ImGuiCol_TableRowBgAlt] = {.038f,.032f,.037f,1};
    c[ImGuiCol_CheckMark] = {.82f,.25f,.30f,1};
}

bool navigationButton(const char* label, const ImVec2& size, bool active = false)
{
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? ImVec4(1.0f,.76f,.78f,1) : ImVec4(.78f,.83f,.89f,1));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.55f,.10f,.15f,.30f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.68f,.12f,.18f,.42f));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    ImGui::PopFont();
    return clicked;
}

bool menuItem(const char* label, bool active = false, bool enabled = true)
{
    if (!enabled) {
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);
        ImGui::BeginDisabled();
    }
    const bool clicked = navigationButton(label, ImVec2(0, 38), active);
    if (!enabled) {
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
    }
    return enabled && clicked;
}

bool lightButton(const char* label, const ImVec2& size=ImVec2(0,0))
{
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.035f,.04f,.05f,1));
    const ImVec4 menuBackground(.86f,.88f,.90f,1);
    ImGui::PushStyleColor(ImGuiCol_Button, menuBackground);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, menuBackground);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, menuBackground);
    const bool clicked=ImGui::Button(label,size);
    ImGui::PopStyleColor(4); return clicked;
}

bool lightSmallButton(const char* label)
{
    ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.035f,.04f,.05f,1));
    const bool clicked=ImGui::SmallButton(label);
    ImGui::PopStyleColor(); return clicked;
}

bool runDashboardImpl(vc::brokers::BrokerManager::Connection& connection,
                      vc::Instrument& selectedInstrument)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "[startup] FAILED during dashboard initialization: " << SDL_GetError() << '\n' << std::flush;
        return false;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("VenomCandle", 1280, 820,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_BORDERLESS,
                                     &window, &renderer)) {
        std::cerr << "[startup] FAILED creating dashboard window: " << SDL_GetError() << '\n' << std::flush;
        SDL_Quit(); return false;
    }
    const bool rendererVsync = SDL_SetRenderVSync(renderer, 1);
    if (!rendererVsync)
        std::cerr << "[startup] Dashboard renderer VSync unavailable; limiting redraw rate.\n" << std::flush;
    SDL_SetWindowMinimumSize(window, 900, 600);
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui::GetIO().IniFilename = nullptr;
    const char* basePathRaw = SDL_GetBasePath();
    std::filesystem::path assetRoot = std::filesystem::current_path();
    if (basePathRaw) {
        const std::string utf8Path(basePathRaw);
        const std::u8string nativeUtf8(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size());
        assetRoot = std::filesystem::path(nativeUtf8);
    }
    if (!std::filesystem::exists(assetRoot / "assets" / "appImages" / "venom-candle-64.png"))
        assetRoot = std::filesystem::current_path();
    {
        const auto iconPath = assetRoot / "assets" / "appImages" / "venom-candle-64.png";
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        if (png_image_begin_read_from_file(&image, iconPath.string().c_str())) {
            image.format = PNG_FORMAT_RGBA;
            std::vector<png_byte> pixels(PNG_IMAGE_SIZE(image));
            if (png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) {
                if (SDL_Surface* icon = SDL_CreateSurfaceFrom(static_cast<int>(image.width),
                        static_cast<int>(image.height), SDL_PIXELFORMAT_RGBA32, pixels.data(),
                        static_cast<int>(image.width * 4))) {
                    SDL_SetWindowIcon(window, icon);
                    SDL_DestroySurface(icon);
                }
            }
            png_image_free(&image);
        }
    }
    if (std::filesystem::exists(assetRoot / "fonts" / "Karla-Regular.ttf"))
        ImGui::GetIO().FontDefault = ImGui::GetIO().Fonts->AddFontFromFileTTF(
            (assetRoot / "fonts" / "Karla-Regular.ttf").string().c_str(), 16.0f);
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
    SDL_Texture* appLogo = vc::terminal::loadPngTexture(renderer,
        assetRoot / "assets" / "appImages" / "venom-candle-64.png");

    // Broker callbacks run on worker/socket threads. Keep a shared gate alive
    // for callbacks that arrive after this dashboard has closed, and drain any
    // callback already using dashboard locals before those locals are destroyed.
    struct CallbackLifetime {
        std::mutex mutex;
        bool active = true;
    };
    auto callbackLifetime = std::make_shared<CallbackLifetime>();

    std::vector<Instrument> instruments;
    std::atomic<bool> catalogReady{false};
    std::thread catalogWorker([&] {
        try {
            instruments = connection.adapter().searchInstruments();
            std::sort(instruments.begin(), instruments.end(), [](const auto& a, const auto& b) {
                return key(a) < key(b);
            });
            instruments.erase(std::unique(instruments.begin(), instruments.end(), [](const auto& a, const auto& b) {
                return key(a) == key(b);
            }), instruments.end());
        } catch (const std::exception& error) {
            std::cerr << "[dashboard] Instrument catalog load failed: " << error.what() << '\n' << std::flush;
        } catch (...) {
            std::cerr << "[dashboard] Instrument catalog load failed with an unknown error.\n" << std::flush;
        }
        catalogReady.store(true, std::memory_order_release);
    });

    std::mutex quoteMutex;
    std::unordered_map<std::string, Quote> quotes;
    std::unordered_map<std::string, double> openingPrices;
    std::unordered_map<std::string, std::vector<double>> priceHistory;
    std::unordered_map<std::string, std::int64_t> priceHistoryMinute;
    std::mutex restFallbackMutex;
    std::deque<std::size_t> restFallbackQueue;
    std::unordered_set<std::string> restFallbackQueued;
    auto nextRestFallbackRequest = std::chrono::steady_clock::time_point{};
    std::mutex indexHistoryMutex;
    std::unordered_map<std::string, std::vector<double>> indexHistory;
    std::unordered_set<std::string> indexHistoryCompleted;
    std::unordered_set<std::string> indexHistoryRequested;
    std::deque<std::size_t> dashboardHistoryQueue;
    bool dashboardHistoryQueuePrepared = false;
    auto nextDashboardHistoryRequest = std::chrono::steady_clock::time_point{};
    struct NiftyIntradaySeries {
        double previousClose = 0.0;
        double dayHigh = 0.0;
        double dayLow = 0.0;
        std::vector<OrderFlowPoint> points;
    };
    std::mutex niftyIntradayMutex;
    std::unordered_map<std::string, NiftyIntradaySeries> niftyIntraday;
    struct Subscription { std::size_t index; std::uint64_t generation; };
    std::unordered_map<std::string, Subscription> subscriptions;
    std::vector<std::uint64_t> dashboardHistoryGenerations;
    // Market-data generations are shared across charts and auxiliary feeds.
    char search[128]{};
    char watchSearch[128]{};
    bool focusSearch = false;
    bool searchPanelOpen = false;
    SearchCategory searchFilter = SearchCategory::All;
    std::vector<std::size_t> indexInstruments, popularInstruments, niftyInstruments, nseIndexInstruments;
    std::vector<std::string> watchlistKeys;
    int selectedNseGroup = 0, nsePage = 0, selectedSector = -1;
    bool watchlistLimitReached = false;
    bool done = false, chosen = false, scannerPage = false;
    const auto brokerLimit = connection.adapter().maxLiveSubscriptions();
    const int prefetchRows = static_cast<int>(std::clamp<std::size_t>(brokerLimit / 20, 1, 8));
    bool catalogOrganized = false;
    vc::scanner::Scanner scanEngine;
    std::vector<std::string> scannerNames = {"Opening Range Breakout", "Relative Volume Surge", "VWAP Reclaim", "GEX Absorption", "Put/Call OI Ratio", "Fresh Session Breakout"};
    std::vector<std::size_t> scannerInstrumentIndices;
    std::size_t scannerRestCursor = 0;
    std::atomic<bool> scannerRestRequestInFlight{false};
    auto nextScannerRestRequest = std::chrono::steady_clock::time_point{};
    int selectedScanner = 0;
    int selectedUniverse = 0;
    float scannerThreshold = 1.8f;
    float scannerMinMove = 0.6f;
    float breakoutMaxMove = 0.25f;
    std::atomic<float> breakoutMaxMoveLive{0.25f};
    using BreakoutTracker = vc::scanner::custom_scanners::SessionBreakoutScanner;
    std::unordered_map<std::string, BreakoutTracker> breakoutTrackers;
    std::unordered_set<std::string> breakoutSeeded, breakoutPending;
    vc::TimestampNs breakoutSessionOpen=0;
    std::uint64_t breakoutEpoch=0;
    std::size_t breakoutCursor=0;
    auto nextBreakoutHistory=std::chrono::steady_clock::time_point{};
    // Called with scannerTickMutex held.
    auto observeBreakout = [&](const std::string& symbolKey, const vc::Tick& tick) {
        const auto it=breakoutTrackers.find(symbolKey);
        const auto session=vc::scanner::custom_scanners::nseSession(tick.timestamp);
        if(it==breakoutTrackers.end() || !session || session->open!=breakoutSessionOpen) return;
        it->second.observe(*session,tick.timestamp,tick.price,breakoutMaxMoveLive.load(std::memory_order_relaxed));
    };
    auto lastScan = std::chrono::steady_clock::time_point{};
    vc::scanner::ScannerResult liveScanResult;
    std::unordered_map<std::string, vc::Tick> scannerTicks;
    std::unordered_map<std::string, std::vector<vc::Tick>> scannerTickHistory;
    std::unordered_map<std::string, double> scannerPreviousCloses;
    std::mutex scannerTickMutex;
    std::vector<std::uint64_t> scannerGenerations;
    std::vector<std::uint64_t> scannerHistoryGenerations;
    std::atomic<bool> scannerFeedActive{false};
    std::atomic<std::uint64_t> scannerFeedEpoch{0};
    bool dashboardFeedPausedForScanner = false;
    std::mutex scannerOptionsMutex;
    std::vector<vc::brokers::OptionInstrument> scannerOptionCatalog;
    std::unordered_map<vc::OptionContractKey, vc::OptionQuoteUpdate, vc::OptionContractKeyHash> scannerOptionQuotes;
    std::atomic<std::size_t> scannerOptionSubscriptions{0};
    std::size_t scannerUnderlyingSubscriptions=0;
    std::size_t scannerGexContractsWithInputs=0, scannerGexLevels=0, scannerFlowReadySymbols=0;

    auto organizeCatalog = [&] {
        if (catalogOrganized || !catalogReady.load(std::memory_order_acquire)) return;
        catalogOrganized = true;
        const std::array<std::string_view,4> indexPriority = {"NIFTY","BANKNIFTY","FINNIFTY","INDIA VIX"};
        for (auto desired : indexPriority) {
            std::optional<std::size_t> bestMatch;
            int bestExchangeScore=-1;
            for (std::size_t i=0; i<instruments.size(); ++i) {
                if(!instruments[i].isIndex || !matchesDashboardIndex(instruments[i], desired)) continue;
                // FINNIFTY is the NSE index. Do not silently relabel the
                // similarly named BSE financial-services index as FINNIFTY.
                if(desired=="FINNIFTY" && instruments[i].exchange!="NSE") continue;
                const int exchangeScore=instruments[i].exchange=="NSE"?3:
                    instruments[i].exchange=="NCX"?2:instruments[i].exchange=="BSE"?1:0;
                if(exchangeScore>bestExchangeScore) { bestMatch=i; bestExchangeScore=exchangeScore; }
            }
            if(bestMatch) indexInstruments.push_back(*bestMatch);
        }
        const std::vector<std::string> preferred = {"RELIANCE","HDFCBANK","ICICIBANK","TCS","INFY","SBIN","BHARTIARTL","ITC"};
        for (const auto& prefix : preferred) {
            std::optional<std::size_t> fallback;
            for (std::size_t i=0; i<instruments.size(); ++i) {
                std::string symbol = instruments[i].symbol;
                std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
                if (!instruments[i].isIndex && symbol.starts_with(prefix)) {
                    if (instruments[i].exchange == "NSE") { popularInstruments.push_back(i); fallback.reset(); break; }
                    if (!fallback) fallback = i;
                }
            }
            if (fallback) popularInstruments.push_back(*fallback);
        }
        for (auto member : kNifty50Symbols) {
            std::optional<std::size_t> fallback;
            for(std::size_t i=0;i<instruments.size();++i) {
                std::string symbol=instruments[i].symbol;
                std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
                const auto colonPos=symbol.find(':');
                const std::string bareSymbol=colonPos==std::string::npos?symbol:symbol.substr(colonPos+1);
                const std::string memberName(member);
                if(instruments[i].exchange=="NSE" && !instruments[i].isIndex &&
                   (bareSymbol==memberName || bareSymbol==memberName+"-EQ")) { niftyInstruments.push_back(i); fallback.reset(); break; }
                if(!fallback && !instruments[i].isIndex && (bareSymbol==memberName || bareSymbol==memberName+"-EQ")) fallback=i;
            }
            if(fallback) niftyInstruments.push_back(*fallback);
        }
        for(std::size_t i=0;i<instruments.size();++i)
            if(instruments[i].isIndex && instruments[i].exchange=="NSE" &&
               indexGroup(instruments[i])!=IndexGroup::Unknown) nseIndexInstruments.push_back(i);
        const auto watchlistPath=assetRoot/"config"/"dashboard_watchlist.txt";
        if(std::filesystem::exists(watchlistPath)) {
            std::ifstream input(watchlistPath); std::string value;
            while(std::getline(input,value) && watchlistKeys.size()<10) if(!value.empty()) watchlistKeys.push_back(value);
        } else {
            for(auto index:popularInstruments) watchlistKeys.push_back(key(instruments[index]));
        }
    };

    auto unsubscribeAll = [&] {
        for (const auto& [symbol, sub] : subscriptions) { (void)symbol; connection.unsubscribe(sub.generation); }
        subscriptions.clear();
    };
    auto stopScannerFeed = [&] {
        scannerFeedActive.store(false, std::memory_order_release);
        ++scannerFeedEpoch;
        { std::lock_guard lock(scannerOptionsMutex);
          for (const auto generation : scannerGenerations) connection.unsubscribe(generation);
          scannerGenerations.clear(); }
        for (const auto generation : scannerHistoryGenerations) connection.unsubscribe(generation);
        scannerHistoryGenerations.clear();
        connection.clearDataCallbacks();
        scannerOptionSubscriptions.store(0,std::memory_order_relaxed);
        scannerUnderlyingSubscriptions=0;
        scannerRestRequestInFlight=false;
        { std::lock_guard lock(scannerTickMutex);
          ++breakoutEpoch; breakoutSessionOpen=0; breakoutTrackers.clear();
          breakoutSeeded.clear(); breakoutPending.clear();
          scannerTicks.clear(); scannerTickHistory.clear(); scannerPreviousCloses.clear(); }
        scannerFeedActive = false;
    };
    auto saveWatchlist = [&] {
        std::error_code ec; std::filesystem::create_directories(assetRoot/"config",ec);
        std::ofstream output(assetRoot/"config"/"dashboard_watchlist.txt",std::ios::trunc);
        for(const auto& item:watchlistKeys) output<<item<<'\n';
    };
    auto recordQuote = [&](const std::string& symbol, const vc::Tick& tick) {
        if (!(tick.price > 0.0) || !std::isfinite(tick.price)) return;
        std::lock_guard lock(quoteMutex);
        auto& q = quotes[symbol];
        if (!q.valid) openingPrices[symbol] = tick.price;
        q.last = tick.price; q.volume += tick.quantity; q.bid = tick.bid; q.ask = tick.ask;
        q.hasPreviousClose = tick.previousClose > 0.0;
        q.change = q.hasPreviousClose ? tick.price-tick.previousClose : tick.price-openingPrices[symbol];
        const double base = q.hasPreviousClose ? tick.previousClose : openingPrices[symbol];
        q.changePercent = base>0.0 ? (q.change/base)*100.0 : 0.0; q.valid = true;
        auto& history = priceHistory[symbol];
        constexpr std::int64_t minuteNs = 60LL * 1'000'000'000LL;
        const auto tickTime = tick.timestamp > 0 ? tick.timestamp :
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        const auto minute = tickTime / minuteNs;
        {
            std::lock_guard lock(niftyIntradayMutex);
            auto& series = niftyIntraday[symbol];
            if (tick.previousClose > 0.0) series.previousClose = tick.previousClose;
            if (series.dayHigh <= 0.0 || tick.price > series.dayHigh) series.dayHigh = tick.price;
            if (series.dayLow <= 0.0 || tick.price < series.dayLow) series.dayLow = tick.price;
            constexpr std::int64_t bucketNs = 5LL * minuteNs;
            const auto bucket = (tickTime / bucketNs) * bucketNs;
            if (series.points.empty() || bucket > series.points.back().timeNs) {
                series.points.push_back(OrderFlowPoint{bucket, tick.price, tick.quantity});
            } else {
                series.points.back().price = tick.price;
                series.points.back().volume += tick.quantity;
            }
        }
        auto& lastMinute = priceHistoryMinute[symbol];
        if (history.empty() || minute > lastMinute) {
            history.push_back(tick.price);
            lastMinute = minute;
        } else if (minute == lastMinute) {
            history.back() = tick.price;
        }
        if (history.size() > 180) history.erase(history.begin(), history.begin() + 60);
    };
    auto toggleWatchlist = [&](std::size_t index) {
        const auto symbolKey=key(instruments[index]);
        const auto it=std::find(watchlistKeys.begin(),watchlistKeys.end(),symbolKey);
        watchlistLimitReached=false;
        if(it==watchlistKeys.end()) {
            if(watchlistKeys.size()>=10) { watchlistLimitReached=true; return; }
            watchlistKeys.push_back(symbolKey);
        } else watchlistKeys.erase(it);
        saveWatchlist();
    };
    auto watchlistIndices = [&] {
        std::vector<std::size_t> result;
        for(const auto& symbolKey:watchlistKeys) {
            const auto it=std::find_if(instruments.begin(),instruments.end(),[&](const auto& instrument){return key(instrument)==symbolKey;});
            if(it!=instruments.end()) result.push_back(static_cast<std::size_t>(it-instruments.begin()));
        }
        return result;
    };
    auto sync = [&](const std::vector<std::size_t>& rows, int first, int last) {
        const int wantedStart = std::max(0, first - prefetchRows);
        const int wantedEnd = std::min(static_cast<int>(rows.size()), last + prefetchRows);
        std::unordered_set<std::string> wanted;
        for (int n = wantedStart; n < wantedEnd; ++n) wanted.insert(key(instruments[rows[static_cast<std::size_t>(n)]]));
        std::vector<std::string> stale;
        for (const auto& [symbol, sub] : subscriptions) { (void)sub; if (!wanted.contains(symbol)) stale.push_back(symbol); }
        for (const auto& symbol : stale) { connection.unsubscribe(subscriptions.at(symbol).generation); subscriptions.erase(symbol); }
        std::size_t budget = connection.adapter().availableLiveSubscriptionSlots();
        auto add = [&](int row) {
            if (row < 0 || row >= static_cast<int>(rows.size())) return;
            const auto index = rows[static_cast<std::size_t>(row)];
            const auto symbol = key(instruments[index]);
            if (subscriptions.contains(symbol)) return;
            if (indexHistoryRequested.contains(symbol)) {
                std::lock_guard historyLock(indexHistoryMutex);
                if (!indexHistoryCompleted.contains(symbol)) return;
            }
            if (budget == 0) {
                if (connection.adapter().restLiveQuoteRequestsPerMinute() > 0 &&
                    connection.adapter().restLiveQuoteBatchSize() > 0) {
                    std::lock_guard fallbackLock(restFallbackMutex);
                    if (restFallbackQueued.insert(symbol).second) restFallbackQueue.push_back(index);
                }
                return;
            }
            const auto generation = vc::nextMarketDataGeneration();
            connection.subscribeLive(instruments[index], generation,
                [&, symbol, lifetime = callbackLifetime](std::uint64_t, vc::Tick tick) {
                    std::lock_guard lifetimeLock(lifetime->mutex);
                    if (!lifetime->active) return;
                    recordQuote(symbol, tick);
                });
            subscriptions.emplace(symbol, Subscription{index, generation}); --budget;
        };
        for (int row = first; row < last; ++row) add(row);
        for (int row = wantedStart; row < wantedEnd; ++row) if (row < first || row >= last) add(row);
    };

    while (!done) {
        const auto frameStart = std::chrono::steady_clock::now();
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) done = true;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) done = true;
        }
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(100);
            continue;
        }
        ImGui_ImplSDLRenderer3_NewFrame(); ImGui_ImplSDL3_NewFrame(); ImGui::NewFrame();
        applyDashboardStyle();
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->WorkPos);
        ImGui::SetNextWindowSize(ImGui::GetMainViewport()->WorkSize);
        ImGui::Begin("##dashboard", nullptr, ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
                     ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings);
        // Top navigation: compact brand mark, search, and future destinations.
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.008f,.009f,.011f,1));
        ImGui::BeginChild("##topbar", ImVec2(0,68), false);
        ImGui::SetCursorPos({24,16});
        if (appLogo) ImGui::Image((ImTextureID)appLogo, ImVec2(36,36));
        ImGui::SameLine(0,28);
        if (navigationButton("##search-icon", ImVec2(42,38))) ImGui::SetKeyboardFocusHere();
        {
            const ImVec2 p = ImGui::GetItemRectMin(); auto* dl = ImGui::GetWindowDrawList();
            dl->AddCircle(ImVec2(p.x+18,p.y+16),6,IM_COL32(199,211,226,255),16,1.8f);
            dl->AddLine(ImVec2(p.x+22,p.y+21),ImVec2(p.x+28,p.y+27),IM_COL32(199,211,226,255),1.8f);
        }
        ImGui::SameLine(0,4); ImGui::SetNextItemWidth(240);
        if (focusSearch) { ImGui::SetWindowFocus(); ImGui::SetKeyboardFocusHere(); focusSearch=false; }
        const bool enter = ImGui::InputTextWithHint("##symbol-search", "Search symbols...", search, sizeof(search),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsItemEdited()) { searchPanelOpen=true; searchFilter=SearchCategory::All; }
        if (ImGui::IsItemClicked() || ImGui::IsItemActive()) searchPanelOpen=true;
        const ImVec2 searchAnchor = ImGui::GetItemRectMin();
        const float searchBottom = ImGui::GetItemRectMax().y;
        ImGui::SameLine(0,20); ImGui::SetCursorPosY(15);
        if (menuItem("Overview", !scannerPage)) scannerPage = false;
        ImGui::SameLine(0,4); if (menuItem("Scanner", scannerPage)) scannerPage = true;
        ImGui::SameLine();
        ImGui::SetCursorPos({ImGui::GetWindowWidth() - 142.0f, 15.0f});
        if (navigationButton("##window-minimize", ImVec2(38, 38))) SDL_MinimizeWindow(window);
        {
            const ImVec2 p = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddLine({p.x + 12, p.y + 25}, {p.x + 26, p.y + 25}, IM_COL32(199, 211, 226, 255), 1.8f);
        }
        ImGui::SameLine(0, 4);
        const bool maximized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
        if (navigationButton("##window-maximize", ImVec2(38, 38))) {
            if (maximized) SDL_RestoreWindow(window); else SDL_MaximizeWindow(window);
        }
        {
            const ImVec2 p = ImGui::GetItemRectMin();
            auto* dl = ImGui::GetWindowDrawList();
            const ImU32 color = IM_COL32(199, 211, 226, 255);
            if (maximized) {
                dl->AddRect({p.x + 14, p.y + 11}, {p.x + 27, p.y + 23}, color, 0, 0, 1.5f);
                dl->AddRect({p.x + 11, p.y + 14}, {p.x + 24, p.y + 27}, color, 0, 0, 1.5f);
            } else {
                dl->AddRect({p.x + 12, p.y + 12}, {p.x + 26, p.y + 26}, color, 0, 0, 1.5f);
            }
        }
        ImGui::SameLine(0, 4);
        if (navigationButton("##window-close", ImVec2(38, 38))) done = true;
        {
            const ImVec2 p = ImGui::GetItemRectMin();
            auto* dl = ImGui::GetWindowDrawList();
            dl->AddLine({p.x + 13, p.y + 13}, {p.x + 25, p.y + 25}, IM_COL32(199, 211, 226, 255), 1.8f);
            dl->AddLine({p.x + 25, p.y + 13}, {p.x + 13, p.y + 25}, IM_COL32(199, 211, 226, 255), 1.8f);
        }
        if(scannerPage && !dashboardFeedPausedForScanner) {
            unsubscribeAll();
            dashboardFeedPausedForScanner=true;
        } else if(!scannerPage) dashboardFeedPausedForScanner=false;
        if (scannerPage && !scannerFeedActive && catalogReady.load(std::memory_order_acquire)) {
            const auto feedEpoch=++scannerFeedEpoch;
            scannerFeedActive.store(true, std::memory_order_release);
            // Scanner data has its own broker subscriptions and storage. Release
            // the overview's subscriptions first so they cannot consume its feed budget.
            unsubscribeAll();
            std::vector<vc::Instrument> underlyings;
            scannerInstrumentIndices.clear();
            std::unordered_map<std::string,std::size_t> equityBySymbol;
            for(std::size_t i=0;i<instruments.size();++i) {
                const auto& instrument=instruments[i];
                if(instrument.exchange!="NSE" || instrument.isIndex || searchCategory(instrument)!=SearchCategory::Stocks) continue;
                std::string symbol=instrument.symbol;
                std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
                if(symbol.ends_with("-EQ")) symbol.resize(symbol.size()-3);
                if(symbol.empty()) continue;
                const auto found=equityBySymbol.find(symbol);
                if(found==equityBySymbol.end() ||
                   (!instruments[found->second].symbol.ends_with("-EQ") && instrument.symbol.ends_with("-EQ"))) equityBySymbol[symbol]=i;
            }
            scannerInstrumentIndices.reserve(equityBySymbol.size());
            for(const auto& [symbol,index]:equityBySymbol) { (void)symbol; scannerInstrumentIndices.push_back(index); }
            std::sort(scannerInstrumentIndices.begin(),scannerInstrumentIndices.end(),[&](auto a,auto b){return instruments[a].symbol<instruments[b].symbol;});
            const std::unordered_set<std::size_t> niftyMembers(niftyInstruments.begin(),niftyInstruments.end());
            for(const auto index:scannerInstrumentIndices)
                if(selectedScanner!=5 || niftyMembers.contains(index)) underlyings.push_back(instruments[index]);
            auto budget=connection.adapter().availableLiveSubscriptionSlots();
            for (const auto& instrument : underlyings) {
                const auto historyKey=key(instrument);
                vc::MarketHistoryRequest historyRequest;
                historyRequest.instrument=instrument; historyRequest.symbol=instrument.symbol;
                historyRequest.timeframe=vc::Timeframe::days(1);
                historyRequest.afterTime=std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count()-2LL*24*60*60*1'000'000'000LL;
                historyRequest.generation=vc::nextMarketDataGeneration();
                scannerHistoryGenerations.push_back(historyRequest.generation);
                connection.requestHistory(historyRequest,[&,historyKey,feedEpoch,lifetime=callbackLifetime](std::uint64_t,vc::MarketHistory history) {
                    std::lock_guard lifetimeLock(lifetime->mutex);
                    if(!lifetime->active) return;
                    if(!scannerFeedActive.load(std::memory_order_acquire) || !history.success || history.candles.empty()) return;
                    std::lock_guard lock(scannerTickMutex);
                    if(feedEpoch!=scannerFeedEpoch.load()) return;
                    const auto closeIndex=history.candles.size()>1?history.candles.size()-2:history.candles.size()-1;
                    scannerPreviousCloses[historyKey]=history.candles[closeIndex].close;
                });
                if (!budget) continue;
                const auto generation=vc::nextMarketDataGeneration();
                scannerGenerations.push_back(generation);
                const auto symbolKey=key(instrument);
                connection.subscribeLive(instrument,generation,[&,symbolKey,feedEpoch,lifetime=callbackLifetime](std::uint64_t,vc::Tick tick) {
                    std::lock_guard lifetimeLock(lifetime->mutex);
                    if(!lifetime->active) return;
                    std::lock_guard lock(scannerTickMutex);
                    if(feedEpoch!=scannerFeedEpoch.load()) return;
                    auto& current=scannerTicks[symbolKey];
                    if (tick.timestamp>=current.timestamp) {
                        current=tick;
                        observeBreakout(symbolKey,tick);
                    }
                    auto& history=scannerTickHistory[symbolKey];
                    history.push_back(tick);
                    if(history.size()>512) history.erase(history.begin(),history.begin()+128);
                });
                ++scannerUnderlyingSubscriptions;
                --budget;
            }
            vc::brokers::BrokerDataCallbacks callbacks;
            callbacks.optionQuote=[&,lifetime=callbackLifetime](const vc::OptionQuoteUpdate& quote) {
                std::lock_guard lifetimeLock(lifetime->mutex);
                if(!lifetime->active) return;
                std::lock_guard lock(scannerOptionsMutex);
                auto& saved=scannerOptionQuotes[quote.contract];
                if(quote.timestamp<saved.timestamp) return;
                saved.contract=quote.contract; saved.timestamp=quote.timestamp;
                if(quote.ltp) saved.ltp=quote.ltp;
                if(quote.openInterest) saved.openInterest=quote.openInterest;
                if(quote.oiChange) saved.oiChange=quote.oiChange;
                if(quote.impliedVolatility) saved.impliedVolatility=quote.impliedVolatility;
                if(quote.delta) saved.delta=quote.delta;
                if(quote.gamma) saved.gamma=quote.gamma;
                if(quote.theta) saved.theta=quote.theta;
                if(quote.vega) saved.vega=quote.vega;
                if(quote.rho) saved.rho=quote.rho;
                if(quote.bid) saved.bid=quote.bid;
                if(quote.ask) saved.ask=quote.ask;
            };
            connection.setDataCallbacks(std::move(callbacks));
            std::vector<vc::Instrument> optionUnderlyings;
            for(auto member:kNifty50Symbols) for(const auto& instrument:underlyings) {
                std::string symbol=instrument.symbol;
                std::transform(symbol.begin(),symbol.end(),symbol.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
                if(symbol==member || symbol==std::string(member)+"-EQ") { optionUnderlyings.push_back(instrument); break; }
            }
            connection.adapter().requestOptionInstruments(optionUnderlyings,[&,underlyings=optionUnderlyings,lifetime=callbackLifetime](std::vector<vc::brokers::OptionInstrument> options) {
                std::lock_guard lifetimeLock(lifetime->mutex);
                if(!lifetime->active) return;
                if(!scannerFeedActive.load(std::memory_order_acquire)) return;
                std::unordered_map<std::string,double> spots;
                { std::lock_guard lock(scannerTickMutex);
                  for(const auto& underlying:underlyings) {
                      const auto it=scannerTicks.find(key(underlying));
                      if(it!=scannerTicks.end()) spots[key(underlying)]=it->second.price;
                  } }
                std::unordered_map<std::string,std::vector<double>> listedStrikes;
                for(const auto& option:options) listedStrikes[key(option.underlying)].push_back(option.strike);
                for(auto& [underlying,strikes]:listedStrikes) {
                    if(spots.contains(underlying) || strikes.empty()) continue;
                    std::sort(strikes.begin(),strikes.end());
                    spots[underlying]=strikes[strikes.size()/2];
                }
                std::sort(options.begin(),options.end(),[&](const auto& left,const auto& right) {
                    const auto l=spots.find(key(left.underlying)), r=spots.find(key(right.underlying));
                    const double ld=l==spots.end()?std::numeric_limits<double>::infinity():std::abs(left.strike-l->second);
                    const double rd=r==spots.end()?std::numeric_limits<double>::infinity():std::abs(right.strike-r->second);
                    return ld<rd;
                });
                { std::lock_guard lock(scannerOptionsMutex); scannerOptionCatalog=options; }
                std::unordered_map<std::string,std::size_t> greekRequestsPerUnderlying;
                std::set<std::pair<std::string,vc::TimestampNs>> requestedGreekExpiries;
                for(const auto& option:options) {
                    const auto underlyingKey=key(option.underlying);
                    if(option.underlying.exchange!="NSE" || greekRequestsPerUnderlying[underlyingKey]>=3) continue;
                    if(requestedGreekExpiries.emplace(underlyingKey,option.expiry).second) {
                        ++greekRequestsPerUnderlying[underlyingKey];
                        connection.adapter().requestOptionGreeks(option.underlying,option.expiry);
                    }
                }
                auto optionBudget=connection.adapter().availableLiveSubscriptionSlots();
                std::unordered_set<std::string> subscribedUnderlyings;
                for(const auto& option:options) {
                    if(!scannerFeedActive.load(std::memory_order_acquire)) break;
                    if(!optionBudget) break;
                    const auto underlyingKey=key(option.underlying);
                    const auto spot=spots.find(underlyingKey);
                    if(spot==spots.end() || std::abs(option.strike-spot->second)>0.04*spot->second) continue;
                    if(subscribedUnderlyings.size()>=12 && !subscribedUnderlyings.contains(underlyingKey)) continue;
                    subscribedUnderlyings.insert(underlyingKey);
                    const auto generation=vc::nextMarketDataGeneration();
                    { std::lock_guard lock(scannerOptionsMutex); scannerGenerations.push_back(generation); }
                    connection.subscribeLive(option.instrument,generation,[](std::uint64_t,vc::Tick){});
                    --optionBudget;
                    scannerOptionSubscriptions.fetch_add(1,std::memory_order_relaxed);
                }
            });
        } else if (!scannerPage && scannerFeedActive) {
            stopScannerFeed();
        }
        // Reserve a separate right-side group for the custom window controls.
        ImGui::SameLine(ImGui::GetWindowWidth()-320); ImGui::SetCursorPosY(15);
        if (navigationButton("About", ImVec2(66,38))) ImGui::OpenPopup("about-popup");
        ImGui::SameLine(0,8);
        if (navigationButton("Account", ImVec2(90,38))) ImGui::OpenPopup("account-popup");
        if (ImGui::BeginPopup("about-popup")) {
            ImGui::TextColored(ImVec4(.35f,.63f,.98f,1), "VENOM CANDLE");
            ImGui::Separator(); ImGui::TextWrapped("A focused market workspace for charts, live data and analysis.");
            ImGui::TextDisabled("Dashboard preview"); ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("account-popup")) {
            ImGui::Text("Connected to %s", connection.adapter().displayName().data());
            ImGui::Separator();
            ImGui::Text("Available live slots: %zu", connection.adapter().availableLiveSubscriptionSlots());
            ImGui::Text("Broker limit: %zu", connection.adapter().maxLiveSubscriptions());
            ImGui::EndPopup();
        }
        {
            const ImVec2 bar = ImGui::GetWindowPos();
            const ImVec2 extent = ImGui::GetWindowSize();
            const float bottom = bar.y + extent.y;
            const float middle = bar.x + extent.x * .5f;
            auto* draw = ImGui::GetWindowDrawList();
            const ImU32 clear = IM_COL32(190, 22, 42, 0);
            const ImU32 glow = IM_COL32(220, 30, 52, 70);
            draw->AddRectFilledMultiColor({bar.x, bottom - 7}, {bar.x + extent.x, bottom - 1},
                clear, clear, glow, glow);
            const ImU32 edge = IM_COL32(112, 14, 30, 230);
            const ImU32 shine = IM_COL32(255, 87, 104, 255);
            draw->AddRectFilledMultiColor({bar.x, bottom - 2}, {middle, bottom}, edge, shine, shine, edge);
            draw->AddRectFilledMultiColor({middle, bottom - 2}, {bar.x + extent.x, bottom}, shine, edge, edge, shine);
        }
        ImGui::EndChild(); ImGui::PopStyleColor();

        ImGui::BeginChild("##page", ImVec2(0,0), false);
        const bool catalogLoaded = catalogReady.load(std::memory_order_acquire);
        organizeCatalog();
        if (catalogLoaded) {
            if (!dashboardHistoryQueuePrepared) {
                dashboardHistoryQueuePrepared = true;
                std::unordered_set<std::string> queuedSymbols;
                auto enqueue = [&](std::size_t index) {
                    if (index >= instruments.size()) return;
                    const auto symbolKey = key(instruments[index]);
                    if (queuedSymbols.insert(symbolKey).second && indexHistoryRequested.insert(symbolKey).second)
                        dashboardHistoryQueue.push_back(index);
                };
                for (const auto index : indexInstruments) enqueue(index);
                for (const auto index : niftyInstruments) enqueue(index);
            }
            if (!dashboardHistoryQueue.empty() && std::chrono::steady_clock::now() >= nextDashboardHistoryRequest) {
                const auto index = dashboardHistoryQueue.front();
                dashboardHistoryQueue.pop_front();
                const auto symbolKey = key(instruments[index]);
                const bool isIndex = instruments[index].isIndex;
                vc::MarketHistoryRequest request;
                request.instrument = instruments[index];
                request.symbol = instruments[index].symbol;
                request.timeframe = isIndex
                    ? (instruments[index].exchange=="NSE" ? vc::Timeframe::minutes(1) : vc::Timeframe::days(1))
                    : vc::Timeframe::minutes(5);
                request.generation = vc::nextMarketDataGeneration();
                dashboardHistoryGenerations.push_back(request.generation);
                const auto nowNs=std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                request.afterTime=nowNs-7LL*24*60*60*1'000'000'000LL;
                connection.requestHistory(request, [&, symbolKey, isIndex, lifetime = callbackLifetime](std::uint64_t, vc::MarketHistory history) {
                    std::lock_guard lifetimeLock(lifetime->mutex);
                    if (!lifetime->active) return;
                    std::vector<double> closes;
                    NiftyIntradaySeries stockSeries;
                    if (history.success && !history.candles.empty()) {
                        constexpr std::int64_t istOffsetNs = 330LL * 60 * 1'000'000'000LL;
                        constexpr std::int64_t dayNs = 24LL * 60 * 60 * 1'000'000'000LL;
                        const auto latestSession = std::max_element(history.candles.begin(), history.candles.end(),
                            [](const vc::Candle& a, const vc::Candle& b) {
                                return a.openTime < b.openTime;
                            });
                        if (latestSession != history.candles.end()) {
                            const auto sessionDay = (latestSession->openTime + istOffsetNs) / dayNs;
                            closes.reserve(history.candles.size());
                            stockSeries.points.reserve(history.candles.size());
                            std::int64_t previousDayTime = 0;
                            for (const auto& candle : history.candles) {
                                const auto candleDay = (candle.openTime + istOffsetNs) / dayNs;
                                if (!isIndex && candleDay < sessionDay && candle.close > 0.0 && std::isfinite(candle.close) && candle.openTime >= previousDayTime) {
                                    previousDayTime = candle.openTime;
                                    stockSeries.previousClose = candle.close;
                                }
                                if (candleDay == sessionDay && candle.close > 0.0 && std::isfinite(candle.close))
                                {
                                    closes.push_back(candle.close);
                                    if (!isIndex) {
                                        stockSeries.points.push_back(OrderFlowPoint{candle.openTime, candle.close, candle.volume});
                                        if (candle.high > 0.0 && (stockSeries.dayHigh <= 0.0 || candle.high > stockSeries.dayHigh)) stockSeries.dayHigh=candle.high;
                                        if (candle.low > 0.0 && (stockSeries.dayLow <= 0.0 || candle.low < stockSeries.dayLow)) stockSeries.dayLow=candle.low;
                                    }
                                }
                            }
                            if (closes.size() > 450) closes.erase(closes.begin(), closes.end() - 450);
                        }
                    }
                    if (isIndex) {
                        std::lock_guard lock(indexHistoryMutex);
                        if (!closes.empty()) indexHistory[symbolKey] = std::move(closes);
                        indexHistoryCompleted.insert(symbolKey);
                    } else {
                        if (!stockSeries.points.empty()) {
                            std::lock_guard lock(niftyIntradayMutex);
                            auto& dst=niftyIntraday[symbolKey];
                            if (dst.previousClose<=0.0) dst.previousClose=stockSeries.previousClose;
                            if (dst.dayHigh<=0.0 || stockSeries.dayHigh>dst.dayHigh) dst.dayHigh=stockSeries.dayHigh;
                            if (dst.dayLow<=0.0 || (stockSeries.dayLow>0.0 && stockSeries.dayLow<dst.dayLow)) dst.dayLow=stockSeries.dayLow;
                            if (dst.points.empty()) dst.points=std::move(stockSeries.points);
                            else {
                                const auto firstLive=dst.points.front().timeNs;
                                std::vector<OrderFlowPoint> merged;
                                merged.reserve(stockSeries.points.size()+dst.points.size());
                                for (const auto& point:stockSeries.points) if (point.timeNs<firstLive) merged.push_back(point);
                                merged.insert(merged.end(),dst.points.begin(),dst.points.end());
                                dst.points=std::move(merged);
                            }
                        }
                        std::lock_guard lock(indexHistoryMutex);
                        indexHistoryCompleted.insert(symbolKey);
                    }
                });
                // Spread dashboard history across providers so startup does not
                // create a burst of requests on brokers with tighter quotas.
                nextDashboardHistoryRequest = std::chrono::steady_clock::now() +
                    (isIndex ? std::chrono::seconds(1) : std::chrono::milliseconds(350));
            }
        }
        auto quoteFor = [&](std::size_t index) {
            std::lock_guard lock(quoteMutex); const auto it=quotes.find(key(instruments[index]));
            return it==quotes.end()?Quote{}:it->second;
        };
        if (scannerPage) {
            ImGui::SetCursorPos({28,22});
            ImGui::TextColored(ImVec4(.96f,.94f,.94f,1), "Market Scanner");
            ImGui::SameLine(0,18); ImGui::TextDisabled("LIVE  ·  NSE");
            ImGui::SetCursorPosY(ImGui::GetCursorPosY()+14); ImGui::SetCursorPosX(28);
            ImGui::TextDisabled("ACTIVE SCREENER"); ImGui::SameLine(118);
            ImGui::SetNextItemWidth(260);
            const int previousScanner=selectedScanner;
            if (ImGui::BeginCombo("##scanner-select", scannerNames[static_cast<std::size_t>(selectedScanner)].c_str())) {
                for (int i=0; i<static_cast<int>(scannerNames.size()); ++i)
                    if (ImGui::Selectable(scannerNames[static_cast<std::size_t>(i)].c_str(), i==selectedScanner)) selectedScanner=i;
                ImGui::EndCombo();
            }
            if(previousScanner!=selectedScanner) {
                if(previousScanner==5 || selectedScanner==5) stopScannerFeed();
                std::lock_guard lock(scannerTickMutex);
                ++breakoutEpoch; breakoutSessionOpen=0; breakoutTrackers.clear();
                breakoutSeeded.clear(); breakoutPending.clear(); breakoutCursor=0;
                nextBreakoutHistory={}; lastScan={}; liveScanResult={};
            }
            ImGui::SameLine(0,22); ImGui::TextDisabled("UNIVERSE"); ImGui::SameLine(0,8); ImGui::SetNextItemWidth(190);
            const char* universeName = "NIFTY 50 stocks";
            if (ImGui::BeginCombo("##scanner-universe", universeName)) {
                if (ImGui::Selectable("NIFTY 50 stocks", selectedUniverse==0)) selectedUniverse=0;
                ImGui::EndCombo();
            }
            ImGui::SameLine(0,16);
            ImGui::TextColored(catalogLoaded?ImVec4(.77f,.31f,.34f,1):ImVec4(.94f,.66f,.27f,1), catalogLoaded?"● LIVE":"● LOADING");
            std::vector<std::size_t> scanRows=scannerInstrumentIndices;
            using SessionBreakout = vc::scanner::custom_scanners::SessionBreakout;
            std::unordered_map<std::string,SessionBreakout> breakoutSignals;
            if(selectedScanner==5) {
                const std::unordered_set<std::size_t> members(niftyInstruments.begin(),niftyInstruments.end());
                std::erase_if(scanRows,[&](auto index){return !members.contains(index);});
                const auto wallNow=std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                const auto session=vc::scanner::custom_scanners::nseSession(wallNow);
                std::lock_guard lock(scannerTickMutex);
                const auto open=session?session->open:0;
                if(open!=breakoutSessionOpen) {
                    ++breakoutEpoch; breakoutSessionOpen=open; breakoutTrackers.clear();
                    breakoutSeeded.clear(); breakoutPending.clear(); breakoutCursor=0;
                    nextBreakoutHistory={}; lastScan={}; liveScanResult={};
                }
                if(session) for(auto index:scanRows) breakoutTrackers.try_emplace(key(instruments[index]));
                const auto steadyNow=std::chrono::steady_clock::now();
                if(session && scannerFeedActive.load(std::memory_order_acquire) &&
                   !scanRows.empty() && steadyNow>=nextBreakoutHistory) {
                    for(std::size_t n=0;n<scanRows.size();++n) {
                        const auto index=scanRows[breakoutCursor++ % scanRows.size()];
                        const auto symbolKey=key(instruments[index]);
                        if(breakoutSeeded.contains(symbolKey) || breakoutPending.contains(symbolKey)) continue;
                        vc::MarketHistoryRequest request;
                        request.instrument=instruments[index]; request.symbol=instruments[index].symbol;
                        request.timeframe=vc::Timeframe::minutes(1); request.afterTime=session->open;
                        request.generation=vc::nextMarketDataGeneration();
                        scannerHistoryGenerations.push_back(request.generation);
                        breakoutPending.insert(symbolKey);
                        const auto epoch=breakoutEpoch;
                        const auto window=*session;
                        connection.requestHistory(request,[&,symbolKey,epoch,window,lifetime=callbackLifetime](std::uint64_t,vc::MarketHistory history) {
                            std::lock_guard lifetimeLock(lifetime->mutex);
                            if(!lifetime->active) return;
                            std::lock_guard tickLock(scannerTickMutex);
                            if(epoch!=breakoutEpoch || !scannerFeedActive.load(std::memory_order_acquire)) return;
                            breakoutPending.erase(symbolKey);
                            if(!history.success) return;
                            double high=0,low=std::numeric_limits<double>::infinity();
                            double activeHigh=0,activeLow=0;
                            std::sort(history.candles.begin(),history.candles.end(),
                                [](const auto& a,const auto& b){return a.openTime<b.openTime;});
                            for(const auto& candle:history.candles) {
                                if(candle.openTime<window.open || candle.openTime>=window.close ||
                                   !std::isfinite(candle.high) || !std::isfinite(candle.low) ||
                                   candle.low<=0 || candle.high<candle.low) continue;
                                // Preserve an already-running breakout when the scanner starts.
                                // Candle closes give a conservative estimate of its original level.
                                if(std::isfinite(candle.close) && candle.close>0 && high>0) {
                                    if(activeHigh>0 && candle.close<=activeHigh) activeHigh=0;
                                    if(activeLow>0 && candle.close>=activeLow) activeLow=0;
                                    if(activeHigh==0 && candle.close>high) activeHigh=high;
                                    if(activeLow==0 && candle.close<low) activeLow=low;
                                }
                                high=std::max(high,candle.high); low=std::min(low,candle.low);
                            }
                            if(high>0 && std::isfinite(low)) {
                                breakoutTrackers.at(symbolKey).seed(window,high,low,activeHigh,activeLow);
                                breakoutSeeded.insert(symbolKey);
                            }
                        });
                        nextBreakoutHistory=steadyNow+std::chrono::milliseconds(350);
                        break;
                    }
                }
                if(session) for(const auto& [symbolKey,tracker]:breakoutTrackers) {
                    if(auto signal=tracker.signal(wallNow,15'000'000'000LL)) breakoutSignals.emplace(symbolKey,*signal);
                }
            }
            std::unordered_map<std::string, vc::Tick> tickSnapshot;
            std::unordered_map<std::string, std::vector<vc::Tick>> tickHistory;
            std::unordered_map<std::string,double> previousCloses;
            { std::lock_guard lock(scannerTickMutex); tickSnapshot=scannerTicks; tickHistory=scannerTickHistory; previousCloses=scannerPreviousCloses; }
            ImGui::SetCursorPosY(ImGui::GetCursorPosY()+15); ImGui::SetCursorPosX(28);
            ImGui::TextDisabled("SCREENER PARAMETERS"); ImGui::SameLine(185);
            if(selectedScanner==0) { ImGui::SetNextItemWidth(180); ImGui::DragFloat("Breakout buffer %",&scannerMinMove,0.05f,0.1f,5.0f,"%.2f%%"); }
            else if(selectedScanner==1) { ImGui::SetNextItemWidth(180); ImGui::DragFloat("Relative volume ≥",&scannerThreshold,0.05f,1.1f,10.0f,"%.1fx"); }
            else if(selectedScanner==2) { ImGui::SetNextItemWidth(180); ImGui::DragFloat("Reclaim move %",&scannerMinMove,0.05f,0.1f,5.0f,"%.2f%%"); }
            else if(selectedScanner==3) { ImGui::SetNextItemWidth(180); ImGui::DragFloat("Signal confidence ≥",&scannerThreshold,0.01f,0.1f,1.0f,"%.2f"); }
            else if(selectedScanner==4) { ImGui::SetNextItemWidth(180); ImGui::DragFloat("Put/Call OI ratio ≥",&scannerThreshold,0.05f,0.0f,10.0f,"%.2f"); }
            else {
                ImGui::SetNextItemWidth(180);
                ImGui::DragFloat("Max distance %",&breakoutMaxMove,0.01f,0.01f,5.0f,"%.2f%%");
                breakoutMaxMoveLive.store(breakoutMaxMove,std::memory_order_relaxed);
                ImGui::SameLine(0,12); ImGui::TextDisabled("Fresh within 15 seconds");
            }
            ImGui::SetCursorPosY(ImGui::GetCursorPosY()+10);
            bool scannerHasOptionCatalog=false;
            { std::lock_guard lock(scannerOptionsMutex); scannerHasOptionCatalog=!scannerOptionCatalog.empty(); }

            // These are the scanner's direct broker ticks, never dashboard quotes.
            const auto now=std::chrono::steady_clock::now();
            const int scannerRequestsPerMinute=connection.adapter().restLiveQuoteRequestsPerMinute();
            const std::size_t scannerBatchSize=connection.adapter().restLiveQuoteBatchSize();
            if(scannerFeedActive.load(std::memory_order_acquire) && scannerRequestsPerMinute>0 && scannerBatchSize>0 &&
               !scannerRestRequestInFlight && !scanRows.empty() && now>=nextScannerRestRequest) {
                std::vector<vc::Instrument> request;
                const std::size_t count=std::min(scannerBatchSize,scanRows.size()); request.reserve(count);
                for(std::size_t n=0;n<count;++n) {
                    const auto index=scanRows[scannerRestCursor%scanRows.size()];
                    request.push_back(instruments[index]); ++scannerRestCursor;
                }
                if(scannerRestCursor>=scanRows.size()) scannerRestCursor=0;
                scannerRestRequestInFlight=true;
                nextScannerRestRequest=now+std::chrono::seconds(std::max(1,60/scannerRequestsPerMinute));
                const auto restEpoch=scannerFeedEpoch.load();
                connection.adapter().requestRestLiveQuotes(std::move(request),[&,restEpoch,lifetime=callbackLifetime](std::vector<vc::brokers::RestLiveQuote> quotes) {
                    std::lock_guard lifetimeLock(lifetime->mutex);
                    if(!lifetime->active) return;
                    std::lock_guard lock(scannerTickMutex);
                    if(restEpoch!=scannerFeedEpoch.load() || !scannerFeedActive.load(std::memory_order_acquire)) return;
                    scannerRestRequestInFlight=false;
                    for(const auto& quote:quotes) {
                        const auto symbolKey=key(quote.instrument);
                        auto& current=scannerTicks[symbolKey];
                        if(current.timestamp==0 || quote.tick.timestamp>=current.timestamp) current=quote.tick;
                        observeBreakout(symbolKey,current);
                        if(quote.tick.previousClose>0) scannerPreviousCloses[symbolKey]=quote.tick.previousClose;
                    }
                });
            }
            if (catalogLoaded && !scanRows.empty() && now-lastScan>=(selectedScanner==5?std::chrono::milliseconds(100):std::chrono::milliseconds(1000))) {
                vc::scanner::MarketDataStore market;
                vc::scanner::Universe universe(std::string(vc::scanner::kNifty50), {});
                std::unordered_map<std::string,vc::scanner::InstrumentId> scanIds;
                for (auto index : scanRows) {
                    const auto& item=instruments[index];
                    vc::scanner::InstrumentInfo info; info.symbol=item.symbol; info.name=item.name; info.exchange=item.exchange;
                    info.assetClass=vc::scanner::AssetClass::Equity;
                    const auto id=market.addInstrument(std::move(info)); universe.add(id);
                    scanIds[key(item)]=id;
                    vc::scanner::MarketSnapshot snap;
                    const auto tick=tickSnapshot.find(key(item));
                    if(tick!=tickSnapshot.end()) { snap.last=tick->second.price; snap.close=tick->second.price;
                        const auto previous=previousCloses.find(key(item));
                        if(previous!=previousCloses.end()) snap.prevClose=previous->second;
                        snap.bid=tick->second.bid>0?tick->second.bid:vc::scanner::kNaN;
                        snap.ask=tick->second.ask>0?tick->second.ask:vc::scanner::kNaN;
                        snap.volume=tick->second.quantity; snap.timestamp=tick->second.timestamp; }
                    market.setSnapshot(id,snap);
                }
                std::string expression;
                if (selectedScanner==0) expression="filter close > 0\nrank change_pct";
                else if (selectedScanner==1) expression="filter close > 0\nrank change_pct";
                else if (selectedScanner==2) expression="filter close > 0\nrank change_pct";
                if(selectedScanner<3) {
                    auto definition=vc::scanner::ScannerDefinition::fromText(expression,scanEngine.config(),&scanEngine.indicators());
                    if(definition) { auto result=scanEngine.run(definition.value(),universe,market); if(result) liveScanResult=std::move(result.value()); }
                } else if(selectedScanner==5) {
                    liveScanResult={};
                    for(const auto& [symbolKey,signal]:breakoutSignals) {
                        const auto id=scanIds.find(symbolKey);
                        const auto tick=tickSnapshot.find(symbolKey);
                        if(id==scanIds.end() || tick==tickSnapshot.end()) continue;
                        const bool high=signal.direction==vc::scanner::custom_scanners::BreakoutDirection::High;
                        const double distance=(tick->second.price/signal.level-1)*100;
                        if((high && distance<=0) || (!high && distance>=0) || std::abs(distance)>breakoutMaxMove) continue;
                        vc::scanner::InstrumentResult row; row.id=id->second;
                        row.symbol=market.instrument(id->second).symbol; row.matched=true;
                        row.rankValue=vc::scanner::Value::of(distance); liveScanResult.rows.push_back(std::move(row));
                    }
                    liveScanResult.stats.evaluated=market.size(); liveScanResult.stats.matched=liveScanResult.rows.size();
                } else {
                    vc::scanner::OptionsData options;
                    std::vector<vc::brokers::OptionInstrument> optionCatalog;
                    { std::lock_guard lock(scannerOptionsMutex); optionCatalog=scannerOptionCatalog; }
                    std::unordered_map<std::string,vc::scanner::InstrumentId> underlyingIds;
                    for(vc::scanner::InstrumentId id=0;id<market.size();++id)
                        underlyingIds[market.instrument(id).exchange+":"+market.instrument(id).symbol]=id;
                    std::uint32_t optionId=static_cast<std::uint32_t>(market.size());
                    std::size_t validGammaOiContracts=0;
                    for(const auto& option:optionCatalog) {
                        const auto under=underlyingIds.find(option.underlying.exchange+":"+option.underlying.symbol);
                        if(under==underlyingIds.end()) continue;
                        vc::scanner::OptionContract contract; contract.id=optionId++; contract.underlying=under->second;
                        contract.expiry=option.expiry; contract.strike=option.strike;
                        contract.right=option.right==vc::OptionRight::Call?vc::scanner::OptionRight::Call:vc::scanner::OptionRight::Put;
                        const vc::OptionContractKey key{option.underlying.cacheKey(),option.expiry,option.strike,option.right};
                        { std::lock_guard lock(scannerOptionsMutex); const auto q=scannerOptionQuotes.find(key);
                          if(q!=scannerOptionQuotes.end()) { const auto& quote=q->second;
                            if(quote.ltp) contract.ltp=*quote.ltp;
                            if(quote.openInterest) contract.openInterest=*quote.openInterest;
                            if(quote.impliedVolatility) contract.iv=*quote.impliedVolatility;
                            if(quote.gamma) contract.gamma=*quote.gamma;
                            if(quote.delta) contract.delta=*quote.delta;
                            if(quote.theta) contract.theta=*quote.theta;
                            if(quote.vega) contract.vega=*quote.vega;
                            if(quote.rho) contract.rho=*quote.rho;
                            if(quote.bid) contract.bid=*quote.bid;
                            if(quote.ask) contract.ask=*quote.ask;
                            contract.timestamp=quote.timestamp; } }
                        if(std::isfinite(contract.gamma) && std::isfinite(contract.openInterest)) ++validGammaOiContracts;
                        options.addContract(std::move(contract));
                    }
                    if(selectedScanner==4) {
                        const auto epochNow=std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
                        std::unordered_map<std::string,vc::TimestampNs> nearestExpiry;
                        for(const auto& option:optionCatalog) {
                            const auto underlying=option.underlying.exchange+":"+option.underlying.symbol;
                            if(!underlyingIds.contains(underlying) || option.expiry<epochNow) continue;
                            auto [it,inserted]=nearestExpiry.emplace(underlying,option.expiry);
                            if(!inserted && option.expiry<it->second) it->second=option.expiry;
                        }
                        struct OiTotals { double calls=0,puts=0; bool hasCall=false,hasPut=false; };
                        std::unordered_map<std::string,OiTotals> totals;
                        {
                            std::lock_guard lock(scannerOptionsMutex);
                            for(const auto& option:optionCatalog) {
                                const auto underlying=option.underlying.exchange+":"+option.underlying.symbol;
                                const auto expiry=nearestExpiry.find(underlying);
                                if(expiry==nearestExpiry.end() || option.expiry!=expiry->second) continue;
                                const vc::OptionContractKey contractKey{option.underlying.cacheKey(),option.expiry,option.strike,option.right};
                                const auto quote=scannerOptionQuotes.find(contractKey);
                                if(quote==scannerOptionQuotes.end() || !quote->second.openInterest || !std::isfinite(*quote->second.openInterest)) continue;
                                auto& sum=totals[underlying];
                                if(option.right==vc::OptionRight::Call) { sum.calls+=*quote->second.openInterest; sum.hasCall=true; }
                                else if(option.right==vc::OptionRight::Put) { sum.puts+=*quote->second.openInterest; sum.hasPut=true; }
                            }
                        }
                        liveScanResult={};
                        for(const auto& [underlying,sum]:totals) {
                            if(!sum.hasCall || !sum.hasPut || sum.calls<=0) continue;
                            const double ratio=sum.puts/sum.calls;
                            if(ratio<scannerThreshold) continue;
                            const auto id=underlyingIds.find(underlying);
                            if(id==underlyingIds.end()) continue;
                            vc::scanner::InstrumentResult row; row.id=id->second;
                            row.symbol=market.instrument(id->second).symbol; row.matched=true;
                            row.rankValue=vc::scanner::Value::of(ratio); liveScanResult.rows.push_back(std::move(row));
                        }
                        liveScanResult.stats.evaluated=market.size();
                        liveScanResult.stats.matched=liveScanResult.rows.size();
                    } else {
                    scannerGexContractsWithInputs=validGammaOiContracts;
                    vc::scanner::custom_scanners::GexAbsorptionScanner customScanner;
                    vc::scanner::Universe universe(std::string(vc::scanner::kNifty50),{});
                    for(vc::scanner::InstrumentId id=0;id<market.size();++id) universe.add(id);
                    customScanner.refreshGex(universe,market,options);
                    scannerGexLevels=customScanner.scan(universe,market,vc::scanner::OrderflowAnalyticsEngine{}).gexLevels.size();
                    vc::scanner::OrderflowAnalyticsEngine orderflow;
                    for(const auto& [symbolKey,id]:scanIds) {
                        const auto history=tickHistory.find(symbolKey);
                        if(history==tickHistory.end()) continue;
                        const auto begin=history->second.size()>64?history->second.end()-64:history->second.begin();
                        for(auto it=begin;it!=history->second.end();++it) {
                            vc::scanner::Trade trade; trade.timestamp=it->timestamp; trade.price=it->price;
                            trade.quantity=it->quantity; trade.sequence=it->sequence;
                            trade.side=it->side==vc::TradeSide::Buy?vc::scanner::TradeSide::Buy:
                                       it->side==vc::TradeSide::Sell?vc::scanner::TradeSide::Sell:vc::scanner::TradeSide::Unknown;
                            orderflow.ingest(market,id,trade,market.snapshot(id));
                        }
                    }
                    const auto signals=customScanner.scan(universe,market,orderflow);
                    scannerFlowReadySymbols=0;
                    for(vc::scanner::InstrumentId id=0;id<market.size();++id)
                        if(orderflow.latest(id).executions>=8) ++scannerFlowReadySymbols;
                    liveScanResult={};
                    for(const auto& signal:signals.signals) {
                        vc::scanner::InstrumentResult row; row.id=signal.instrument; row.symbol=market.instrument(signal.instrument).symbol; row.matched=true;
                        row.rankValue=vc::scanner::Value::of(signal.confidence); liveScanResult.rows.push_back(std::move(row));
                    }
                    liveScanResult.stats.evaluated=market.size(); liveScanResult.stats.matched=liveScanResult.rows.size();
                    }
                }
                lastScan=now;
            }
            ImGui::SetCursorPosX(28); ImGui::TextColored(ImVec4(.94f,.91f,.91f,1),"RESULTS");
            ImGui::SameLine(0,12); ImGui::TextDisabled("%zu matches  ·  %zu instruments",liveScanResult.stats.matched,scanRows.size());
            if(selectedScanner==3) {
                std::size_t optionQuoteCount=0, optionCatalogCount=0;
                { std::lock_guard lock(scannerOptionsMutex);
                  optionQuoteCount=scannerOptionQuotes.size(); optionCatalogCount=scannerOptionCatalog.size(); }
                const std::size_t liveUnderlyingCount=tickSnapshot.size();
                const char* gexStatus="GEX scan is starting.";
                if(!catalogLoaded) gexStatus="Waiting for the broker instrument catalog.";
                else if(scanRows.empty()) gexStatus="No NIFTY 50 symbols matched the broker instrument catalog.";
                else if(!scannerFeedActive.load(std::memory_order_acquire)) gexStatus="Scanner broker feed is paused.";
                else if(liveUnderlyingCount==0) gexStatus="No live underlying ticks received yet.";
                else if(!scannerHasOptionCatalog) gexStatus="Broker returned no option contracts yet.";
                else if(optionQuoteCount==0) gexStatus="Option contracts loaded; waiting for broker option quotes.";
                else if(scannerGexContractsWithInputs==0) gexStatus="Option quotes received, but none has both gamma and open interest.";
                else if(scannerGexLevels==0) gexStatus="Gamma and open interest received; no usable GEX levels were calculated.";
                else if(scannerFlowReadySymbols==0) gexStatus="GEX levels ready; collecting at least 8 underlying trades per symbol.";
                else if(liveScanResult.stats.matched==0) gexStatus="Scan ran across live data; no absorption condition matched.";
                else gexStatus="Live absorption signals found.";
                ImGui::SetCursorPosX(28);
                ImGui::TextColored(liveScanResult.stats.matched?ImVec4(.27f,.84f,.59f,1):ImVec4(.72f,.75f,.80f,1),"%s",gexStatus);
                ImGui::SetCursorPosX(28);
                ImGui::TextDisabled("Underlyings %zu/%zu live (%zu subscribed)  ·  Option contracts %zu  ·  Quotes %zu  ·  Gamma/OI %zu  ·  GEX levels %zu  ·  Flow ready %zu  ·  Option subscriptions %zu",
                    liveUnderlyingCount,scanRows.size(),scannerUnderlyingSubscriptions,optionCatalogCount,optionQuoteCount,
                    scannerGexContractsWithInputs,scannerGexLevels,scannerFlowReadySymbols,scannerOptionSubscriptions.load(std::memory_order_relaxed));
            }
            ImGui::SetCursorPosY(ImGui::GetCursorPosY()+8); ImGui::SetCursorPosX(28);
            ImGui::BeginChild("##scanner-results",ImVec2(-28,-1),true);
            if(ImGui::BeginTable("##scanner-result-table",5,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_ScrollY|ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_Sortable)) {
                ImGui::TableSetupColumn("COMPANY",ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("MARKET PRICE",ImGuiTableColumnFlags_WidthFixed,135);
                ImGui::TableSetupColumn(selectedScanner==5?"DIRECTION":"1D PRICE CHANGE",ImGuiTableColumnFlags_WidthFixed,155);
                ImGui::TableSetupColumn(selectedScanner==5?"SESSION LEVEL":"1D VOLUME CHANGE",ImGuiTableColumnFlags_WidthFixed,165);
                ImGui::TableSetupColumn(selectedScanner==5?"DISTANCE %":selectedScanner==0?"BREAKOUT %":selectedScanner==1?"REL. VOLUME":selectedScanner==2?"VWAP GAP %":selectedScanner==3?"CONFIDENCE":"PUT/CALL OI",ImGuiTableColumnFlags_WidthFixed,135);
                ImGui::TableHeadersRow();
                auto sortSpecs=ImGui::TableGetSortSpecs();
                auto volumeDeltaPct=[&](const std::string& symbolKey) {
                    const auto hist=tickHistory.find(symbolKey); if(hist==tickHistory.end()||hist->second.size()<16) return 0.0;
                    const auto n=hist->second.size(); double recent=0,prior=0;
                    for(std::size_t j=n-8;j<n;++j) recent+=hist->second[j].quantity;
                    for(std::size_t j=n-16;j<n-8;++j) prior+=hist->second[j].quantity;
                    return prior>0?(recent/prior-1.0)*100.0:0.0;
                };
                auto vwapGapPct=[&](const std::string& symbolKey, double price) {
                    const auto hist=tickHistory.find(symbolKey); if(hist==tickHistory.end()||hist->second.empty()) return 0.0;
                    double weighted=0,volume=0; for(const auto& sample:hist->second) {weighted+=sample.price*sample.quantity; volume+=sample.quantity;}
                    const double vwap=volume>0?weighted/volume:0; return vwap>0?(price/vwap-1.0)*100.0:0.0;
                };
                std::vector<const vc::scanner::InstrumentResult*> visible;
                for(const auto& result:liveScanResult.rows) if(result.matched) {
                    const auto it=std::find_if(scanRows.begin(),scanRows.end(),[&](auto index){return instruments[index].symbol==result.symbol;});
                    if(it==scanRows.end()) continue;
                    const auto index=*it; const auto tick=tickSnapshot.find(key(instruments[index]));
                    const auto previous=previousCloses.find(key(instruments[index]));
                    const double change=(tick!=tickSnapshot.end()&&previous!=previousCloses.end()&&previous->second>0)?(tick->second.price/previous->second-1.0)*100.0:0.0;
                    if(selectedScanner==0 && change<scannerMinMove) continue;
                    if(selectedScanner==1) {
                        const auto hist=tickHistory.find(key(instruments[index]));
                        double recent=0,prior=0; if(hist!=tickHistory.end()&&hist->second.size()>=16) {
                            const auto n=hist->second.size(); for(std::size_t j=n-8;j<n;++j) recent+=hist->second[j].quantity;
                            for(std::size_t j=n-16;j<n-8;++j) prior+=hist->second[j].quantity;
                        }
                        const double ratio=prior>0?recent/prior:0; if(ratio<scannerThreshold) continue;
                    }
                    if(selectedScanner==2 && (change<scannerMinMove || tick==tickSnapshot.end() || vwapGapPct(key(instruments[index]),tick->second.price)<=0)) continue;
                    if(selectedScanner==3 && result.rankValue.valid && result.rankValue.number<scannerThreshold) continue;
                    if(selectedScanner==4 && (!result.rankValue.valid || result.rankValue.number<scannerThreshold)) continue;
                    if(selectedScanner==5) {
                        const auto signal=breakoutSignals.find(key(instruments[index]));
                        if(signal==breakoutSignals.end() || tick==tickSnapshot.end()) continue;
                        const double distance=(tick->second.price/signal->second.level-1)*100;
                        const bool high=signal->second.direction==vc::scanner::custom_scanners::BreakoutDirection::High;
                        if((high && distance<=0) || (!high && distance>=0) || std::abs(distance)>breakoutMaxMove) continue;
                    }
                    visible.push_back(&result);
                }
                if(sortSpecs && sortSpecs->SpecsCount>0) {
                    const auto spec=sortSpecs->Specs[0]; const int column=spec.ColumnIndex; const bool asc=spec.SortDirection==ImGuiSortDirection_Ascending;
                    std::stable_sort(visible.begin(),visible.end(),[&](const auto* a,const auto* b) {
                        auto idxA=std::find_if(scanRows.begin(),scanRows.end(),[&](auto i){return instruments[i].symbol==a->symbol;});
                        auto idxB=std::find_if(scanRows.begin(),scanRows.end(),[&](auto i){return instruments[i].symbol==b->symbol;});
                        if(idxA==scanRows.end()||idxB==scanRows.end()) return false;
                        const auto ta=tickSnapshot.find(key(instruments[*idxA])),tb=tickSnapshot.find(key(instruments[*idxB]));
                        const auto pa=previousCloses.find(key(instruments[*idxA])),pb=previousCloses.find(key(instruments[*idxB]));
                        double va=0,vb=0;
                        if(column==0) return asc?a->symbol<b->symbol:a->symbol>b->symbol;
                        if(column==1) {va=ta==tickSnapshot.end()?0:ta->second.price; vb=tb==tickSnapshot.end()?0:tb->second.price;}
                        if(selectedScanner==5 && column>=2) {
                            if(column==4) {va=a->rankValue.number; vb=b->rankValue.number;}
                            else if(column==2) {va=a->rankValue.number>0?1:0; vb=b->rankValue.number>0?1:0;}
                            else {
                                const auto sa=breakoutSignals.find(key(instruments[*idxA]));
                                const auto sb=breakoutSignals.find(key(instruments[*idxB]));
                                va=sa==breakoutSignals.end()?0:sa->second.level;
                                vb=sb==breakoutSignals.end()?0:sb->second.level;
                            }
                            return asc?va<vb:va>vb;
                        }
                        if(column==2) {va=ta==tickSnapshot.end()||pa==previousCloses.end()||pa->second<=0?0:(ta->second.price/pa->second-1)*100; vb=tb==tickSnapshot.end()||pb==previousCloses.end()||pb->second<=0?0:(tb->second.price/pb->second-1)*100;}
                        if(column==3) {va=volumeDeltaPct(key(instruments[*idxA])); vb=volumeDeltaPct(key(instruments[*idxB]));}
                        if(column==4) {va=a->rankValue.valid?a->rankValue.number:0; vb=b->rankValue.valid?b->rankValue.number:0;}
                        return asc?va<vb:va>vb;
                    });
                    sortSpecs->SpecsDirty=false;
                }
                for(const auto* result:visible) {
                    const auto it=std::find_if(scanRows.begin(),scanRows.end(),[&](auto index){return instruments[index].symbol==result->symbol;});
                    if(it==scanRows.end()) continue;
                    const auto index=*it; const auto tick=tickSnapshot.find(key(instruments[index]));
                    const auto previous=previousCloses.find(key(instruments[index]));
                    const double change=tick!=tickSnapshot.end()&&previous!=previousCloses.end()&&previous->second>0?(tick->second.price/previous->second-1)*100:0;
                    const auto hist=tickHistory.find(key(instruments[index])); double relVol=0;
                    if(hist!=tickHistory.end()&&hist->second.size()>=16) {const auto n=hist->second.size(); double a=0,b=0; for(std::size_t j=n-8;j<n;++j)a+=hist->second[j].quantity; for(std::size_t j=n-16;j<n-8;++j)b+=hist->second[j].quantity; if(b>0)relVol=a/b;}
                    if(selectedScanner==5) {
                        const auto signal=breakoutSignals.find(key(instruments[index]));
                        if(signal==breakoutSignals.end() || tick==tickSnapshot.end()) continue;
                        const bool high=signal->second.direction==vc::scanner::custom_scanners::BreakoutDirection::High;
                        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(result->symbol.c_str());
                        ImGui::TableSetColumnIndex(1); ImGui::Text("₹ %.2f",tick->second.price);
                        ImGui::TableSetColumnIndex(2); ImGui::TextColored(high?ImVec4(.27f,.84f,.59f,1):ImVec4(.94f,.40f,.40f,1),"%s",high?"High breakout":"Low breakout");
                        ImGui::TableSetColumnIndex(3); ImGui::Text("₹ %.2f",signal->second.level);
                        ImGui::TableSetColumnIndex(4); ImGui::Text("%+.2f%%",(tick->second.price/signal->second.level-1)*100);
                        continue;
                    }
                    ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextColored(ImVec4(.91f,.88f,.88f,1),"%s",instruments[index].name.empty()?result->symbol.c_str():instruments[index].name.c_str()); ImGui::SameLine(); ImGui::TextDisabled("%s",result->symbol.c_str());
                    ImGui::TableSetColumnIndex(1); if(tick!=tickSnapshot.end()) ImGui::Text("₹ %.2f",tick->second.price); else ImGui::TextDisabled("Waiting");
                    ImGui::TableSetColumnIndex(2); ImGui::TextColored(change>=0?ImVec4(.79f,.34f,.36f,1):ImVec4(.69f,.72f,.75f,1),"%+.2f%%",change);
                    ImGui::TableSetColumnIndex(3); if(hist!=tickHistory.end()&&hist->second.size()>=16) {const double volumeChange=volumeDeltaPct(key(instruments[index])); ImGui::TextColored(volumeChange>=0?ImVec4(.79f,.34f,.36f,1):ImVec4(.69f,.72f,.75f,1),"%+.1f%%",volumeChange);} else ImGui::TextDisabled("Collecting");
                    ImGui::TableSetColumnIndex(4); if(selectedScanner==1) ImGui::Text("%.2fx",relVol);
                    else if(selectedScanner==2&&tick!=tickSnapshot.end()) ImGui::Text("%+.2f%%",vwapGapPct(key(instruments[index]),tick->second.price));
                    else if((selectedScanner==3||selectedScanner==4)&&result->rankValue.valid) ImGui::Text("%.2f",result->rankValue.number);
                    else ImGui::Text("%+.2f%%",change);
                }
                ImGui::EndTable();
            }
            if(selectedScanner==5) {
                std::lock_guard lock(scannerTickMutex);
                ImGui::TextDisabled("Session history ready: %zu / %zu  ·  Waiting for fresh live breaks",
                                    breakoutSeeded.size(),scanRows.size());
            }
            if((selectedScanner==3 || selectedScanner==4) && !scannerHasOptionCatalog) ImGui::TextDisabled("Waiting for the broker options catalog and live option quotes...");
            else if(liveScanResult.stats.evaluated==0) ImGui::TextDisabled(catalogLoaded?"Waiting for live quotes from the broker...":"Loading the broker instrument catalog...");
            ImGui::EndChild();
        } else {
        std::vector<std::size_t> rows;
        std::string query=search;
        std::transform(query.begin(),query.end(),query.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        for (std::size_t i=0;catalogLoaded && !query.empty() && i<instruments.size();++i) {
            const auto& instrument = instruments[i];
            if(searchFilter != SearchCategory::All && searchCategory(instrument) != searchFilter) continue;
            const bool exchangeMatches = instrument.exchange.size() == query.size() &&
                std::equal(instrument.exchange.begin(), instrument.exchange.end(), query.begin(),
                    [](unsigned char a, unsigned char b) { return std::tolower(a) == b; });
            if (containsIgnoreCase(instrument.symbol, query) ||
                containsIgnoreCase(instrument.name, query) || exchangeMatches) {
                if (searchCategory(instrument) == SearchCategory::Stocks) {
                    const auto firstDerivative=std::find_if(rows.begin(),rows.end(),[&](auto index) {
                        return searchCategory(instruments[index]) != SearchCategory::Stocks;
                    });
                    rows.insert(firstDerivative,i);
                    if (rows.size()>50) rows.pop_back();
                } else if (rows.size()<50) rows.push_back(i);
            }
        }
        if (!query.empty() && catalogLoaded && enter && !rows.empty()) { selectedInstrument=instruments[rows.front()]; chosen=true; done=true; }
        ImGui::SetCursorPos({28,22});
        {
            static const char* groupNames[] = {"Broad market","Sectoral","Thematic","Strategy"};
            auto findEquity = [&](std::string_view symbol) -> std::optional<std::size_t> {
                for (std::size_t i=0;i<instruments.size();++i) {
                    if (instruments[i].exchange=="NSE" && !instruments[i].isIndex) {
                        const auto sym=upper(instruments[i].symbol);
                        if (sym==symbol || sym==std::string(symbol)+"-EQ") return i;
                    }
                }
                return std::nullopt;
            };
            auto findIndex = [&](std::string_view wanted) -> std::optional<std::size_t> {
                for (auto i:indexInstruments) {
                    if (matchesDashboardIndex(instruments[i], wanted)) return i;
                }
                return std::nullopt;
            };
            std::vector<std::size_t> groupRows;
            for (auto i:nseIndexInstruments)
                if (static_cast<int>(indexGroup(instruments[i]))==selectedNseGroup) groupRows.push_back(i);
            const int pageSize=20;
            const int pageCount=std::max(1,static_cast<int>((groupRows.size()+pageSize-1)/pageSize));
            nsePage=std::clamp(nsePage,0,pageCount-1);
            const auto pageBegin=static_cast<std::size_t>(nsePage*pageSize);
            std::vector<std::size_t> visibleGroupRows;
            for(std::size_t n=pageBegin;n<std::min(groupRows.size(),pageBegin+pageSize);++n) visibleGroupRows.push_back(groupRows[n]);

            std::vector<std::size_t> sectorStocks;
            if(selectedSector>=0 && selectedSector<static_cast<int>(kSectorConstituents.size())) {
                for(auto symbol:kSectorConstituents[static_cast<std::size_t>(selectedSector)].second)
                    if(!symbol.empty()) if(auto idx=findEquity(symbol)) sectorStocks.push_back(*idx);
            }
            std::vector<std::size_t> overviewRows=indexInstruments;
            const auto currentWatchlist=watchlistIndices();
            overviewRows.insert(overviewRows.end(),currentWatchlist.begin(),currentWatchlist.end());
            overviewRows.insert(overviewRows.end(),visibleGroupRows.begin(),visibleGroupRows.end());
            overviewRows.insert(overviewRows.end(),niftyInstruments.begin(),niftyInstruments.end());
            overviewRows.insert(overviewRows.end(),sectorStocks.begin(),sectorStocks.end());
            std::unordered_set<std::size_t> seen;
            std::erase_if(overviewRows,[&](std::size_t i){return !seen.insert(i).second;});
            if(catalogLoaded && !overviewRows.empty()) sync(overviewRows,0,static_cast<int>(overviewRows.size()));

            const int quoteRequestsPerMinute = connection.adapter().restLiveQuoteRequestsPerMinute();
            const std::size_t quoteBatchSize = connection.adapter().restLiveQuoteBatchSize();
            if (quoteRequestsPerMinute > 0 && quoteBatchSize > 0 &&
                std::chrono::steady_clock::now() >= nextRestFallbackRequest) {
                std::vector<std::size_t> fallbackIndices;
                {
                    std::lock_guard fallbackLock(restFallbackMutex);
                    while (!restFallbackQueue.empty() && fallbackIndices.size() < quoteBatchSize) {
                        fallbackIndices.push_back(restFallbackQueue.front());
                        restFallbackQueue.pop_front();
                    }
                }
                if (!fallbackIndices.empty()) {
                    std::vector<vc::Instrument> fallbackInstruments;
                    fallbackInstruments.reserve(fallbackIndices.size());
                    for (const auto index : fallbackIndices)
                        if (index < instruments.size()) fallbackInstruments.push_back(instruments[index]);
                    const auto interval = std::chrono::seconds(std::max(1, 60 / quoteRequestsPerMinute));
                    nextRestFallbackRequest = std::chrono::steady_clock::now() + interval;
                    connection.adapter().requestRestLiveQuotes(std::move(fallbackInstruments),
                        [&, fallbackIndices = std::move(fallbackIndices), lifetime = callbackLifetime](std::vector<vc::brokers::RestLiveQuote> quotes) {
                            std::lock_guard lifetimeLock(lifetime->mutex);
                            if (!lifetime->active) return;
                            for (const auto& quote : quotes) recordQuote(key(quote.instrument), quote.tick);
                            std::lock_guard fallbackLock(restFallbackMutex);
                            for (const auto index : fallbackIndices) restFallbackQueue.push_back(index);
                        });
                }
            }

            // Index charts share one continuous ticker strip.
            const std::array<std::string_view,4> indexNames={"NIFTY 50","NIFTY BANK","FINNIFTY","INDIA VIX"};
            const std::size_t tickerCount=indexNames.size();
            ImGui::TextColored(ImVec4(.88f,.91f,.96f,1),"INDEX TICKER");
            constexpr float tickerCardWidth=190.0f, tickerGap=8.0f, tickerStride=tickerCardWidth+tickerGap;
            const float stripCycle=static_cast<float>(tickerCount)*tickerStride;
            ImGui::BeginChild("##market-ticker-strip",ImVec2(0,126),true,
                              ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
            const auto stripNow=std::chrono::steady_clock::now();
            static const auto stripStart=stripNow;
            const float scrollPhase=stripCycle>0.0f?
                std::fmod(std::chrono::duration<float>(stripNow-stripStart).count()*48.0f,stripCycle):0.0f;
            const std::size_t firstItem=tickerStride>0.0f?static_cast<std::size_t>(scrollPhase/tickerStride):0;
            const float itemOffset=std::fmod(scrollPhase,tickerStride);
            const ImVec2 stripOrigin=ImGui::GetCursorScreenPos();
            const ImVec2 stripSize=ImGui::GetContentRegionAvail();
            auto* stripDraw=ImGui::GetWindowDrawList();
            stripDraw->PushClipRect(stripOrigin,ImVec2(stripOrigin.x+stripSize.x,stripOrigin.y+stripSize.y),true);
            const std::size_t visibleItems=static_cast<std::size_t>(std::ceil((stripSize.x+itemOffset)/tickerStride))+1;
            for(std::size_t visible=0;visible<visibleItems && tickerCount>0;++visible) {
                const std::size_t n=(firstItem+visible)%tickerCount;
                const auto instrumentIndex=findIndex(indexNames[n]);
                const float x=stripOrigin.x+static_cast<float>(visible)*tickerStride-itemOffset;
                const float y=stripOrigin.y;
                const ImVec2 cardMin(x,y), cardMax(x+tickerCardWidth,y+96.0f);
                stripDraw->AddRectFilled(cardMin,cardMax,IM_COL32(5,6,8,255),5.0f);
                stripDraw->AddRect(cardMin,cardMax,IM_COL32(35,39,45,255),5.0f);

                Quote q{};
                std::vector<double> prices;
                std::string_view label=indexNames[n];
                if(instrumentIndex) {
                    const auto& instrument=instruments[*instrumentIndex];
                    q=quoteFor(*instrumentIndex);
                    const auto symbolKey=key(instrument);
                    { std::lock_guard lock(indexHistoryMutex); const auto it=indexHistory.find(symbolKey); if(it!=indexHistory.end())prices=it->second; }
                    { std::lock_guard lock(quoteMutex); const auto it=priceHistory.find(symbolKey); if(it!=priceHistory.end())prices.insert(prices.end(),it->second.begin(),it->second.end()); }
                }
                const ImU32 textColor=IM_COL32(148,168,191,255);
                stripDraw->AddText(ImVec2(x+10.0f,y+7.0f),textColor,label.data(),label.data()+label.size());
                char priceText[40]{};
                if(q.valid) std::snprintf(priceText,sizeof(priceText),"%.2f",q.last);
                else std::snprintf(priceText,sizeof(priceText),"--");
                const ImVec2 priceSize=ImGui::CalcTextSize(priceText);
                stripDraw->AddText(ImVec2(x+tickerCardWidth-priceSize.x-10.0f,y+7.0f),
                                   IM_COL32(225,231,239,255),priceText);
                char changeText[40]{};
                ImU32 changeColor=IM_COL32(120,133,151,255);
                if(q.valid && q.hasPreviousClose) {
                    std::snprintf(changeText,sizeof(changeText),"%+.2f%%",q.changePercent);
                    changeColor=q.change>=0?IM_COL32(59,209,146,255):IM_COL32(245,84,96,255);
                } else std::snprintf(changeText,sizeof(changeText),"Waiting for quote");
                stripDraw->AddText(ImVec2(x+10.0f,y+28.0f),changeColor,changeText);

                const ImVec2 graphMin(x+10.0f,y+54.0f), graphMax(x+tickerCardWidth-10.0f,y+84.0f);
                stripDraw->AddLine(ImVec2(graphMin.x,graphMax.y),ImVec2(graphMax.x,graphMax.y),IM_COL32(65,75,90,90),1.0f);
                if(prices.size()>1) {
                    const auto mm=std::minmax_element(prices.begin(),prices.end());
                    const double low=*mm.first, high=*mm.second;
                    const double range=std::max(high-low,std::max(std::abs(high)*1e-6,1e-6));
                    const std::size_t sampleStep=std::max<std::size_t>(1,(prices.size()-1+63)/64);
                    ImVec2 last{};
                    bool haveLast=false;
                    const ImU32 lineColor=q.valid&&q.change<0?IM_COL32(239,79,89,255):IM_COL32(39,198,132,255);
                    for(std::size_t p=0;p<prices.size();p+=sampleStep) {
                        const float px=graphMin.x+(graphMax.x-graphMin.x)*static_cast<float>(p)/static_cast<float>(prices.size()-1);
                        const float py=graphMax.y-2.0f-static_cast<float>((prices[p]-low)/range)*(graphMax.y-graphMin.y-4.0f);
                        const ImVec2 point(px,py);
                        if(haveLast) stripDraw->AddLine(last,point,lineColor,1.4f);
                        last=point;
                        haveLast=true;
                    }
                    const std::size_t p=prices.size()-1;
                    const ImVec2 finalPoint(graphMax.x,graphMax.y-2.0f-static_cast<float>((prices.back()-low)/range)*(graphMax.y-graphMin.y-4.0f));
                    if(haveLast) stripDraw->AddLine(last,finalPoint,lineColor,1.4f);
                    stripDraw->AddCircleFilled(finalPoint,2.0f,lineColor);
                }
            }
            stripDraw->PopClipRect();
            ImGui::EndChild();
            ImGui::Dummy(ImVec2(0,12));

            // NIFTY 50 OrderFlow panel: built from current quotes and the
            // dashboard's timestamped, one-minute live price history.
            {
                static OrderFlowPanelState orderFlowState;
                std::vector<OrderFlowQuoteEntry> flowQuotes;
                flowQuotes.reserve(niftyInstruments.size());
                auto cleanTicker = [](std::string_view raw) {
                    const auto colon = raw.find(':');
                    if (colon != std::string_view::npos) raw.remove_prefix(colon + 1);
                    if (raw.size() > 3 && raw.substr(raw.size() - 3) == "-EQ") raw.remove_suffix(3);
                    return std::string(raw);
                };
                for (const auto index : niftyInstruments) {
                    if (index >= instruments.size()) continue;
                    const auto& instrument = instruments[index];
                    const auto symbolKey = key(instrument);
                    const Quote quote = quoteFor(index);
                    NiftyIntradaySeries series;
                    {
                        std::lock_guard lock(niftyIntradayMutex);
                        const auto history=niftyIntraday.find(symbolKey);
                        if (history!=niftyIntraday.end()) series=history->second;
                    }
                    OrderFlowQuoteEntry entry;
                    entry.instrumentIndex = index;
                    entry.symbol = cleanTicker(instrument.symbol);
                    entry.fullSymbol = instrument.symbol;
                    entry.name = instrument.name;
                    entry.last = quote.valid ? quote.last : (series.points.empty() ? 0.0 : series.points.back().price);
                    entry.bid = quote.bid;
                    entry.ask = quote.ask;
                    entry.volume = quote.volume;
                    entry.intraday = std::move(series.points);
                    entry.dayHigh = series.dayHigh;
                    entry.dayLow = series.dayLow;
                    // Prefer the prior session close reconstructed from candle
                    // history; some broker ticks report a zero/incorrect day
                    // baseline after hours.
                    entry.hasPreviousClose = series.previousClose > 0.0;
                    if (entry.hasPreviousClose) entry.previousClose = series.previousClose;
                    else if (quote.valid && quote.hasPreviousClose && quote.last - quote.change > 0.0) {
                        entry.previousClose = quote.last - quote.change;
                        entry.hasPreviousClose = true;
                    }
                    entry.change = entry.hasPreviousClose ? entry.last - entry.previousClose : 0.0;
                    entry.changePercent = entry.hasPreviousClose ? entry.change / entry.previousClose * 100.0 : 0.0;
                    for (const auto& point : entry.intraday) {
                        if (point.price <= 0.0 || !std::isfinite(point.price)) continue;
                        entry.dayLow = entry.dayLow > 0.0 ? std::min(entry.dayLow, point.price) : point.price;
                        entry.dayHigh = std::max(entry.dayHigh, point.price);
                    }
                    if (quote.valid && entry.intraday.empty()) {
                        const auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
                        entry.intraday.push_back(OrderFlowPoint{nowNs, quote.last, quote.volume});
                        entry.dayLow = entry.dayHigh = quote.last;
                    }
                    if (entry.last > 0.0 && (quote.valid || !entry.intraday.empty())) flowQuotes.push_back(std::move(entry));
                }
                std::vector<OrderFlowSectorEntry> flowSectors;
                for (const auto& sector : kSectorConstituents) {
                    OrderFlowSectorEntry entry;
                    entry.label = std::string(sector.first);
                    double total = 0.0;
                    for (const auto& quote : flowQuotes) {
                        const auto symbol = upper(quote.symbol);
                        for (const auto constituent : sector.second) {
                            if (!constituent.empty() && symbol == upper(std::string(constituent))) {
                                total += quote.changePercent;
                                ++entry.constituentCount;
                                entry.constituentSymbols.push_back(quote.symbol);
                                break;
                            }
                        }
                    }
                    if (entry.constituentCount > 0) {
                        entry.changePercent = total / entry.constituentCount;
                        entry.valid = true;
                        flowSectors.push_back(std::move(entry));
                    }
                }
                double niftyChange = 0.0;
                if (!flowQuotes.empty()) {
                    for (const auto& quote : flowQuotes) niftyChange += quote.changePercent;
                    niftyChange /= flowQuotes.size();
                }
                int clickedIndex = -1;
                drawOrderFlowMarketPanel(flowQuotes, flowSectors, niftyChange, orderFlowState, clickedIndex);
                if (clickedIndex >= 0 && static_cast<std::size_t>(clickedIndex) < instruments.size()) {
                    selectedInstrument = instruments[static_cast<std::size_t>(clickedIndex)];
                    chosen = true;
                    done = true;
                }
                ImGui::Dummy(ImVec2(0, 12));
            }

            // Historical one-minute closes with one live point per minute.
            ImGui::TextColored(ImVec4(.88f,.91f,.96f,1),"INDEX PRICE HISTORY + LIVE");
            const float chartGap=12.0f, chartW=(ImGui::GetContentRegionAvail().x-chartGap)/2;
            for(std::size_t n=0;n<indexNames.size();++n) {
                if(n%2) ImGui::SameLine(0,chartGap);
                auto idx=findIndex(indexNames[n]);
                ImGui::BeginChild(("##chart-card-"+std::to_string(n)).c_str(),ImVec2(chartW,248),true);
                Quote q{}; std::vector<double> hist;
                if(idx) {
                    q=quoteFor(*idx);
                    const auto symbolKey=key(instruments[*idx]);
                    { std::lock_guard lock(indexHistoryMutex); const auto it=indexHistory.find(symbolKey); if(it!=indexHistory.end())hist=it->second; }
                    { std::lock_guard lock(quoteMutex); const auto it=priceHistory.find(symbolKey); if(it!=priceHistory.end())hist.insert(hist.end(),it->second.begin(),it->second.end()); }
                }
                ImGui::TextColored(ImVec4(.58f,.66f,.76f,1),"%s",indexNames[n].data());
                if(q.valid) ImGui::SameLine(ImGui::GetWindowWidth()-94),ImGui::Text("%.2f",q.last);
                if(hist.size()>1) drawLiveChart(hist,ImVec2(std::max(40.0f,chartW-24),190),
                    q.change<0?IM_COL32(239,79,89,255):IM_COL32(39,198,132,255));
                else {
                    ImGui::Dummy(ImVec2(1,190));
                    ImGui::TextDisabled(idx?"Waiting for historical prices":"Index unavailable in broker catalog");
                }
                ImGui::EndChild();
            }
            ImGui::Dummy(ImVec2(0,12));

            // Breadth and watchlist/movers.
            std::size_t advances=0,declines=0,unchanged=0;
            double breadthAbove=0.0;
            std::vector<std::pair<std::size_t,Quote>> movers;
            for(auto i:niftyInstruments) {
                const Quote q=quoteFor(i);
                if(!q.valid || !q.hasPreviousClose) continue;
                if(q.changePercent>0.0001) ++advances;
                else if(q.changePercent< -0.0001) ++declines;
                else ++unchanged;
                if(q.last>0 && q.change>0.0) breadthAbove+=1.0;
                movers.emplace_back(i,q);
            }
            std::sort(movers.begin(),movers.end(),[](const auto&a,const auto&b){return a.second.changePercent>b.second.changePercent;});
            const std::size_t breadthN=advances+declines+unchanged;
            const float breadthW=ImGui::GetContentRegionAvail().x;
            ImGui::BeginChild("##breadth",ImVec2(0,88),true);
            ImGui::TextColored(ImVec4(.88f,.92f,.97f,1),"NIFTY 50  |  MARKET BREADTH");
            ImGui::SameLine(ImGui::GetWindowWidth()-150);
            ImGui::TextDisabled("%zu / 50 valid quotes",breadthN);
            const float barW=ImGui::GetContentRegionAvail().x;
            const float barY=ImGui::GetCursorScreenPos().y+4;
            auto* dl=ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(ImGui::GetCursorScreenPos().x,barY),ImVec2(ImGui::GetCursorScreenPos().x+barW,barY+9),IM_COL32(39,46,57,255),4);
            if(breadthN) {
                const float advW=barW*static_cast<float>(advances)/breadthN;
                const float decW=barW*static_cast<float>(declines)/breadthN;
                dl->AddRectFilled(ImVec2(ImGui::GetCursorScreenPos().x,barY),ImVec2(ImGui::GetCursorScreenPos().x+advW,barY+9),IM_COL32(36,185,124,255),4);
                dl->AddRectFilled(ImVec2(ImGui::GetCursorScreenPos().x+advW,barY),ImVec2(ImGui::GetCursorScreenPos().x+advW+decW,barY+9),IM_COL32(218,72,82,255),4);
            }
            ImGui::Dummy(ImVec2(0,16));
            ImGui::TextColored(ImVec4(.23f,.82f,.57f,1),"UP %zu",advances); ImGui::SameLine(0,24);
            ImGui::TextColored(ImVec4(.96f,.37f,.42f,1),"DOWN %zu",declines); ImGui::SameLine(0,24);
            ImGui::TextColored(ImVec4(.65f,.70f,.77f,1),"FLAT %zu",unchanged); ImGui::SameLine(0,24);
            if(declines) ImGui::Text("A/D  %.2f",static_cast<double>(advances)/declines);
            else if(advances) ImGui::Text("A/D  inf");
            else ImGui::TextDisabled("A/D  --");
            ImGui::SameLine(0,24);
            if(breadthN) ImGui::Text("Above close  %.1f%%",100.0*breadthAbove/breadthN);
            else ImGui::TextDisabled("Above close  --");
            ImGui::EndChild();

            const float leftW=ImGui::GetContentRegionAvail().x*.48f;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 10));
            ImGui::BeginChild("##watchlist-panel",ImVec2(leftW,310),true);
            ImGui::PopStyleVar();
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
            ImGui::TextColored(ImVec4(.90f,.93f,.97f,1),"WATCHLIST");
            ImGui::SameLine(0,12);
            if(ImGui::SmallButton("+ Add")) { watchSearch[0]='\0'; ImGui::OpenPopup("##add-watch-stock"); }
            ImGui::SameLine(); ImGui::TextDisabled("%zu / 10",currentWatchlist.size());
            if(ImGui::BeginPopup("##add-watch-stock")) {
                ImGui::TextUnformatted("Add to watchlist");
                if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                ImGui::SetNextItemWidth(320);
                ImGui::InputTextWithHint("##watch-search","Search stock or company",watchSearch,sizeof(watchSearch));
                ImGui::Separator();
                ImGui::BeginChild("##watch-search-results",ImVec2(360,240),false);
                const std::string query=upper(watchSearch);
                std::size_t found=0;
                if(!query.empty()) for(std::size_t i=0;i<instruments.size() && found<50;++i) {
                    const auto& ins=instruments[i];
                    if(ins.isIndex || (upper(ins.symbol).find(query)==std::string::npos && upper(ins.name).find(query)==std::string::npos)) continue;
                    ++found;
                    const bool watched=std::find(watchlistKeys.begin(),watchlistKeys.end(),key(ins))!=watchlistKeys.end();
                    ImGui::PushID(static_cast<int>(i));
                    if(watched) ImGui::TextDisabled("%s (added)",ins.symbol.c_str());
                    else if(ImGui::Selectable((ins.symbol+"  |  "+ins.exchange).c_str())) {
                        toggleWatchlist(i);
                        if(watchlistKeys.size()<=10 && std::find(watchlistKeys.begin(),watchlistKeys.end(),key(ins))!=watchlistKeys.end())
                            ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
                if(query.empty()) ImGui::TextDisabled("Type a symbol or company name.");
                else if(!found) ImGui::TextDisabled("No matching stocks.");
                if(watchlistKeys.size()>=10) ImGui::TextDisabled("Watchlist is full.");
                ImGui::EndChild();
                ImGui::EndPopup();
            }
            ImGui::Separator();
            if(ImGui::BeginTable("##watch-table",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("SYMBOL",ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("LTP",ImGuiTableColumnFlags_WidthFixed,90);
                ImGui::TableSetupColumn("DAY %",ImGuiTableColumnFlags_WidthFixed,76);
                ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,28);
                for(auto i:currentWatchlist) {
                    const auto& ins=instruments[i]; const Quote q=quoteFor(i);
                    ImGui::PushID(static_cast<int>(i)); ImGui::TableNextRow(ImGuiTableRowFlags_None,36);
                    ImGui::TableSetColumnIndex(0);
                    if(ImGui::Selectable(ins.symbol.c_str())){selectedInstrument=ins;chosen=true;done=true;}
                    ImGui::TableSetColumnIndex(1); if(q.valid)ImGui::Text("%.2f",q.last);else ImGui::TextDisabled("--");
                    ImGui::TableSetColumnIndex(2); if(q.valid&&q.hasPreviousClose)ImGui::TextColored(q.change>=0?ImVec4(.23f,.82f,.57f,1):ImVec4(.96f,.37f,.42f,1),"%+.2f",q.changePercent);else ImGui::TextDisabled("--");
                    ImGui::TableSetColumnIndex(3); if(ImGui::SmallButton("x"))toggleWatchlist(i);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if(currentWatchlist.empty()) ImGui::TextDisabled("Use + Add to search for a stock.");
            if(watchlistLimitReached) ImGui::TextColored(ImVec4(.96f,.65f,.25f,1),"Watchlist limit reached.");
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::SameLine(0,10);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 10));
            ImGui::BeginChild("##movers-panel",ImVec2(0,310),true);
            ImGui::PopStyleVar();
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
            ImGui::TextColored(ImVec4(.90f,.93f,.97f,1),"NIFTY 50 MOVERS");
            ImGui::SameLine(ImGui::GetWindowWidth()-95); ImGui::TextDisabled("%zu live",movers.size());
            ImGui::Separator();
            const float half=(ImGui::GetContentRegionAvail().x-10)/2;
            for(int side=0;side<2;++side) {
                if(side)ImGui::SameLine(0,10);
                ImGui::BeginChild(side?"##top-losers":"##top-gainers",ImVec2(half,250),false);
                ImGui::Indent(8);
                ImGui::TextColored(side?ImVec4(.96f,.37f,.42f,1):ImVec4(.23f,.82f,.57f,1),side?"LOSERS":"GAINERS");
                int shown=0;
                for(std::size_t n=0;n<movers.size()&&shown<5;++n) {
                    const auto& e=side?movers[movers.size()-1-n]:movers[n];
                    if((side==0&&e.second.changePercent<0)||(side==1&&e.second.changePercent>=0))continue;
                    const auto& ins=instruments[e.first];
                    if(ImGui::Selectable(ins.symbol.c_str(),false,0,ImVec2(0,36))){selectedInstrument=ins;chosen=true;done=true;}
                    ImGui::SameLine(ImGui::GetWindowWidth()-70);
                    ImGui::TextColored(side?ImVec4(.96f,.37f,.42f,1):ImVec4(.23f,.82f,.57f,1),"%+.2f%%",e.second.changePercent);
                    ++shown;
                }
                if(!shown)ImGui::TextDisabled("No valid quotes");
                ImGui::Unindent(8);
                ImGui::EndChild();
            }
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::Dummy(ImVec2(0,12));

            // Explicit index universe classification. Unknown instruments are excluded.
            ImGui::TextColored(ImVec4(.90f,.93f,.97f,1),selectedSector<0?"INDEX UNIVERSE":"SECTOR CONSTITUENTS");
            if(selectedSector>=0 && ImGui::SmallButton("< Back to sectors")) selectedSector=-1;
            if(selectedSector>=0) {
                ImGui::SameLine(0,12);
                ImGui::TextColored(ImVec4(.55f,.64f,.75f,1),"%s",kSectorConstituents[static_cast<std::size_t>(selectedSector)].first.data());
                ImGui::BeginChild("##sector-stocks",ImVec2(0,245),false);
                if(sectorStocks.empty()) ImGui::TextDisabled("No mapped constituents found in the NSE instrument catalog.");
                const float avail=ImGui::GetContentRegionAvail().x, tileGap=8;
                const int cols=std::max(2,std::min(6,static_cast<int>((avail+tileGap)/180)));
                const float tw=(avail-tileGap*(cols-1))/cols;
                for(std::size_t n=0;n<sectorStocks.size();++n) {
                    if(n%static_cast<std::size_t>(cols))ImGui::SameLine(0,tileGap);
                    const auto i=sectorStocks[n]; const auto& ins=instruments[i]; const Quote q=quoteFor(i);
                    const float mag=q.valid&&q.hasPreviousClose?std::clamp(static_cast<float>(std::abs(q.changePercent))/3.0f,0.0f,1.0f):0;
                    ImVec4 bg(.075f,.085f,.105f,1);
                    if(q.valid&&q.hasPreviousClose&&q.changePercent>.02)bg=ImVec4(.025f,.16f+.22f*mag,.105f,1);
                    else if(q.valid&&q.hasPreviousClose&&q.changePercent<-.02)bg=ImVec4(.20f+.25f*mag,.045f,.06f,1);
                    ImGui::PushID(static_cast<int>(i)); ImGui::PushStyleColor(ImGuiCol_Button,bg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(bg.x+.05f,bg.y+.05f,bg.z+.05f,1));
                    char label[128]; std::snprintf(label,sizeof(label),"%s\n%.2f   %+.2f%%",ins.symbol.c_str(),q.valid?q.last:0.0,q.valid&&q.hasPreviousClose?q.changePercent:0.0);
                    if(!q.valid)std::snprintf(label,sizeof(label),"%s\nAwaiting quote",ins.symbol.c_str());
                    if(ImGui::Button(label,ImVec2(tw,76))){selectedInstrument=ins;chosen=true;done=true;}
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\n%s\nLTP %.2f | Change %+.2f%% | Volume %.0f",ins.name.c_str(),ins.symbol.c_str(),q.last,q.changePercent,q.volume);
                    ImGui::PopStyleColor(2);ImGui::PopID();
                }
                ImGui::EndChild();
            } else {
                ImGui::BeginChild("##nse-heatmap",ImVec2(0,330),false);
                for(int g=0;g<4;++g) {
                    const auto count=std::count_if(nseIndexInstruments.begin(),nseIndexInstruments.end(),[&](auto i){return static_cast<int>(indexGroup(instruments[i]))==g;});
                    ImGui::PushID(g);
                    if(g)ImGui::SameLine(0,8);
                    if(ImGui::Selectable((std::string(groupNames[g])+"  "+std::to_string(count)).c_str(),selectedNseGroup==g,0,ImVec2(130,28))) {selectedNseGroup=g;nsePage=0;}
                    ImGui::PopID();
                }
                if(pageCount>1) {
                    ImGui::SameLine(ImGui::GetWindowWidth()-135);
                    if(ImGui::SmallButton("Prev"))nsePage=std::max(0,nsePage-1);
                    ImGui::SameLine();ImGui::TextDisabled("%d/%d",nsePage+1,pageCount);ImGui::SameLine();
                    if(ImGui::SmallButton("Next"))nsePage=std::min(pageCount-1,nsePage+1);
                }
                ImGui::Separator();
                const float avail=ImGui::GetContentRegionAvail().x, tileGap=8;
                const int cols=std::max(2,std::min(7,static_cast<int>((avail+tileGap)/175)));
                const float tw=(avail-tileGap*(cols-1))/cols;
                for(std::size_t n=0;n<visibleGroupRows.size();++n) {
                    if(n%static_cast<std::size_t>(cols))ImGui::SameLine(0,tileGap);
                    const auto i=visibleGroupRows[n]; const auto& ins=instruments[i]; const Quote q=quoteFor(i);
                    const float mag=q.valid&&q.hasPreviousClose?std::clamp(static_cast<float>(std::abs(q.changePercent))/3.0f,0.0f,1.0f):0;
                    ImVec4 bg(.075f,.085f,.105f,1);
                    if(q.valid&&q.hasPreviousClose&&q.changePercent>.02)bg=ImVec4(.025f,.15f+.25f*mag,.095f,1);
                    else if(q.valid&&q.hasPreviousClose&&q.changePercent<-.02)bg=ImVec4(.19f+.27f*mag,.04f,.055f,1);
                    ImGui::PushID(static_cast<int>(i));ImGui::PushStyleColor(ImGuiCol_Button,bg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(bg.x+.055f,bg.y+.055f,bg.z+.055f,1));
                    char label[160];std::snprintf(label,sizeof(label),"%s\n%.2f   %+.2f%%",ins.name.c_str(),q.last,q.changePercent);
                    if(!q.valid)std::snprintf(label,sizeof(label),"%s\nAwaiting quote",ins.name.c_str());
                    if(ImGui::Button(label,ImVec2(tw,76))) {
                        bool drilled=false;
                        if(selectedNseGroup==1) {
                            const auto nm=upper(ins.name), sym=upper(ins.symbol);
                            for(std::size_t si=0;si<kSectorConstituents.size();++si) {
                                const std::string sector(kSectorConstituents[si].first);
                                const std::string shortName=sector.substr(6);
                                if(nm==sector || nm=="NIFTY "+shortName || sym==sector || sym==shortName) {
                                    selectedSector=static_cast<int>(si); drilled=true; break;
                                }
                            }
                        }
                        if(!drilled){selectedInstrument=ins;chosen=true;done=true;}
                    }
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\n%s\nLTP %.2f | Change %+.2f%% | Bid %.2f | Ask %.2f | Volume %.0f",ins.name.c_str(),ins.symbol.c_str(),q.last,q.changePercent,q.bid,q.ask,q.volume);
                    ImGui::PopStyleColor(2);ImGui::PopID();
                }
                if(visibleGroupRows.empty())ImGui::TextDisabled(catalogLoaded?"No classified instruments in this category.":"Loading instrument catalog...");
                ImGui::EndChild();
                ImGui::TextDisabled("Select a sector index, then use its constituent view.");
            }
        }
        if (searchPanelOpen && !query.empty()) {
            ImGui::SetNextWindowPos({searchAnchor.x,searchBottom+8},ImGuiCond_Always);
            const float searchHeight=std::clamp(112.0f + 40.0f * static_cast<float>(rows.size()),
                                               140.0f, 360.0f);
            ImGui::SetNextWindowSize({500,searchHeight},ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(14,12));
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(8,6));
            ImGui::Begin("##dashboard-search-results",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|
                ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::TextColored(ImVec4(.94f,.96f,.99f,1),"Search results");
            constexpr const char* filters[]={"All","Stocks","Futures","Options","Commodity"};
            constexpr SearchCategory categories[]={SearchCategory::All,SearchCategory::Stocks,SearchCategory::Futures,SearchCategory::Options,SearchCategory::Commodity};
            for(int f=0;f<5;++f) {
                if(f) ImGui::SameLine(0,6);
                const bool selected=searchFilter==categories[f];
                ImGui::PushStyleColor(ImGuiCol_Button,selected?ImVec4(.48f,.12f,.17f,1):ImVec4(.10f,.14f,.19f,1));
                if(ImGui::SmallButton(filters[f])) searchFilter=categories[f];
                ImGui::PopStyleColor();
            }
            ImGui::Separator();
            if (!catalogLoaded) ImGui::TextDisabled("Loading the instrument catalog...");
            else if (rows.empty()) ImGui::TextDisabled("No results for this search and filter.");
            else {
                if (ImGui::BeginTable("##market-table",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|
                                       ImGuiTableFlags_ScrollY|ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn("INSTRUMENT",ImGuiTableColumnFlags_WidthFixed,230);
                    ImGui::TableSetupColumn("EXCHANGE",ImGuiTableColumnFlags_WidthFixed,85);
                    ImGui::TableSetupColumn("WATCHLIST",ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableHeadersRow(); ImGuiListClipper clip; clip.Begin(static_cast<int>(rows.size()));
                    while(clip.Step()) {
                        for(int r=clip.DisplayStart;r<clip.DisplayEnd;++r) {
                            const auto& instrument=instruments[rows[static_cast<std::size_t>(r)]];
                            ImGui::PushID(static_cast<int>(rows[static_cast<std::size_t>(r)])); ImGui::TableNextRow(ImGuiTableRowFlags_None,40);
                            ImGui::TableSetColumnIndex(0);
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f,(28.0f-ImGui::GetTextLineHeight())*.5f));
                            if(ImGui::Selectable(instrument.symbol.c_str())) {
                                selectedInstrument=instrument; chosen=true; done=true;
                            }
                            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s",instrument.name.c_str());
                            ImGui::TableSetColumnIndex(1);
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f,(28.0f-ImGui::GetTextLineHeight())*.5f));
                            ImGui::TextColored(ImVec4(.53f,.60f,.70f,1),"%s",instrument.exchange.c_str());
                            ImGui::TableSetColumnIndex(2);
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f,(28.0f-ImGui::GetFrameHeight())*.5f));
                            const bool watched=std::find(watchlistKeys.begin(),watchlistKeys.end(),key(instrument))!=watchlistKeys.end();
                            ImGui::PushStyleColor(ImGuiCol_Button,watched?ImVec4(.10f,.30f,.23f,1):ImVec4(.34f,.12f,.17f,1));
                            if(ImGui::Button(watched?"Added":"+ Add",ImVec2(72,ImGui::GetFrameHeight())))toggleWatchlist(rows[static_cast<std::size_t>(r)]);
                            ImGui::PopStyleColor();
                            ImGui::PopID();
                        }
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::End();
            ImGui::PopStyleVar(2);
        }
        }
        ImGui::EndChild(); ImGui::End();
        ImGui::Render(); SDL_SetRenderDrawColor(renderer,0,0,0,255); SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer); SDL_RenderPresent(renderer);
        if (!rendererVsync) {
            const auto elapsed = std::chrono::steady_clock::now() - frameStart;
            constexpr auto frameBudget = std::chrono::milliseconds(16);
            if (elapsed < frameBudget)
                SDL_Delay(static_cast<Uint32>(std::chrono::duration_cast<std::chrono::milliseconds>(frameBudget - elapsed).count()));
        }
    }
    {
        std::lock_guard lifetimeLock(callbackLifetime->mutex);
        callbackLifetime->active = false;
    }
    unsubscribeAll();
    stopScannerFeed();
    for (const auto generation : dashboardHistoryGenerations) connection.unsubscribe(generation);
    dashboardHistoryGenerations.clear();
    catalogWorker.join();
    if (appLogo) SDL_DestroyTexture(appLogo);
    ImGui_ImplSDLRenderer3_Shutdown(); ImGui_ImplSDL3_Shutdown(); ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window);
    if (!chosen) SDL_Quit();
    return chosen;
}

} // namespace

bool runDashboard(vc::brokers::BrokerManager::Connection& connection, vc::Instrument& selectedInstrument)
{ return runDashboardImpl(connection, selectedInstrument); }

} // namespace vc::ui
