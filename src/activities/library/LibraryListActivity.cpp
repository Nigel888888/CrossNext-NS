#include "LibraryListActivity.h"

#include <ContentVisibility.h>
#include <Epub.h>
#include <FreeInkUIIcon.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <PaintClock.h>
#include <Utf8.h>
#include <Xtc.h>
#include <SDCardManager.h>

#include "../../lib/GfxRenderer/ChromeRegion.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps_local/home/CoverSceneCache.h"
#include "apps_local/library/CollectionActions.h"
#include "apps_local/library/CollectionStore.h"
#include "apps_local/library/CollectionsActivity.h"
#include "apps_local/library/LibraryEntryBackdrop.h"
#include "apps_local/library/LibraryFinishedBooks.h"
#include "apps_local/library/LibraryLoadingNotice.h"
#include "apps_local/ui/PageIndicator.h"
#include "apps_local/ui/PixelMenuTheme.h"
#include "components/NavBar.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/headerIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/BookProgress.h"

namespace fui = freeink::ui;

namespace {
constexpr int SIDE_PADDING = 12;
constexpr unsigned long LONG_PRESS_MS = 1000;
constexpr unsigned long COVER_IDLE_MS = 250;
constexpr unsigned long COVER_PREFETCH_IDLE_MS = 80;

constexpr int RECENT_TAB = 0;
constexpr bool isDescending(library::SortOrder order) {
  return order == library::SortOrder::RecentDesc || order == library::SortOrder::TitleDesc ||
         order == library::SortOrder::AuthorDesc || order == library::SortOrder::AuthorFirstDesc ||
         order == library::SortOrder::SeriesDesc || order == library::SortOrder::GenreDesc ||
         order == library::SortOrder::DateAddedDesc;
}
constexpr bool isRecentSort(library::SortOrder order) {
  // v16: DateAdded and Recent share the same on-disk arrival permutation, so
  // the fast pinned/cached path applies to both directions of each.
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc ||
         order == library::SortOrder::DateAddedAsc || order == library::SortOrder::DateAddedDesc;
}
constexpr bool isFacetSort(library::SortOrder order) {
  return order == library::SortOrder::SeriesAsc || order == library::SortOrder::SeriesDesc ||
         order == library::SortOrder::GenreAsc || order == library::SortOrder::GenreDesc;
}
constexpr bool isAuthorSort(library::SortOrder order) {
  return order == library::SortOrder::AuthorAsc || order == library::SortOrder::AuthorDesc ||
         order == library::SortOrder::AuthorFirstAsc || order == library::SortOrder::AuthorFirstDesc;
}
constexpr bool isGroupedOrder(library::SortOrder order) {
  return isAuthorSort(order) || isFacetSort(order) || order == library::SortOrder::TitleAsc ||
         order == library::SortOrder::TitleDesc;
}

// v34: Library activities are recreated on every top-level navigation switch.
// Keep a compact, revision-checked session outside the activity so the next
// instance can start in Ready state and reuse the existing cover scene cache.
struct LibrarySession {
  bool valid = false;
  uint32_t contentRevision = 0;
  uint8_t metadata = 0;
  uint8_t visibility = 0;
  int view = 0;
  int activeTabIndex = 0;
  library::SortOrder sortOrder = library::SortOrder::DateAddedDesc;
  uint8_t descendingTabs = 1u << 0;
  bool groupsCollapsed = false;
  bool degraded = false;
  bool filterFailed = false;
  std::string query;
  std::string headerSearchTitle;
  library::LibraryFilter facetFilter;
  library::Facet facetKind = library::Facet::Author;
  char filterStatus[128]{};
  std::vector<fui::ListNav> tabNavs;
  fui::ListNav homeNav;
  fui::ListNav expandedNav;
  fui::ListNav preferencesNav;

  bool matches() const {
    return valid && contentRevision && contentRevision == library::libraryContentRevision() &&
           metadata == static_cast<uint8_t>(SETTINGS.libraryUseMetadata != 0) &&
           visibility == content::VISIBILITY_VERSION;
  }
};
LibrarySession gLibrarySession;

}  // namespace

LibraryListActivity::LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiTabListActivity("Library", renderer, mappedInput, true) {
  setInterfaceFontSection(menufont::Section::Library);
}

void LibraryListActivity::saveResidentSession() {
  if (!libraryReady()) {
    gLibrarySession.valid = false;
    return;
  }
  auto& s = gLibrarySession;
  s.valid = true;
  s.contentRevision = library::libraryContentRevision();
  s.metadata = static_cast<uint8_t>(SETTINGS.libraryUseMetadata != 0);
  s.visibility = content::VISIBILITY_VERSION;
  s.view = static_cast<int>(view);
  s.activeTabIndex = activeTabIndex;
  s.sortOrder = sortOrder;
  s.descendingTabs = descendingTabs;
  s.groupsCollapsed = groupsCollapsed;
  s.degraded = degraded;
  s.filterFailed = filterFailed;
  s.query = query;
  s.headerSearchTitle = headerSearchTitle;
  s.facetFilter = facetFilter;
  s.facetKind = facetKind;
  std::memcpy(s.filterStatus, filterStatus, sizeof(filterStatus));
  s.tabNavs = tabNavs;
  s.homeNav = homeNav;
  s.expandedNav = expandedNav;
  s.preferencesNav = preferencesNav;
}

bool LibraryListActivity::restoreResidentSession() {
  if (!gLibrarySession.matches()) return false;
  const auto& s = gLibrarySession;
  view = View::Books;
  activeTabIndex = std::clamp(s.activeTabIndex, 0, tabCount() - 1);
  sortOrder = s.sortOrder;
  descendingTabs = s.descendingTabs;
  groupsCollapsed = s.groupsCollapsed;
  degraded = s.degraded;
  filterFailed = s.filterFailed;
  query = s.query;
  headerSearchTitle = s.headerSearchTitle;
  facetFilter = s.facetFilter;
  facetKind = s.facetKind;
  std::memcpy(filterStatus, s.filterStatus, sizeof(filterStatus));
  if (s.tabNavs.size() == static_cast<size_t>(tabCount()))
    tabNavs = s.tabNavs;
  homeNav = s.homeNav;
  expandedNav = s.expandedNav;
  preferencesNav = s.preferencesNav;
  sessionRestored = true;
  LOG_DBG("LIB", "session restore revision=%u ring=%d", s.contentRevision, ringPos());
  return true;
}

void LibraryListActivity::onEnter() {
  entryStartedAt = millis();
  // Register the shell before any index, pruning, or cover I/O.
  RenderLock lock(*this);
  // NSReaderOS / NeuInk build: Library opens straight onto the 3x3 recent
  // cover grid. The old BookOrbit landing page is not used -- its cards had
  // no working touch routing on this device and its stat labels overlapped.
  view = View::Books;
  homeNav.reset();
  homeCountsReady = false;
  homeCardTotal = 0;
  homeCardFree = 0;
  activeTabIndex = 0;
  // v16: landing grid is fixed to date-added order (newest first). No sort
  // control is drawn any more, so the stored direction only flips the order.
  descendingTabs = SETTINGS.librarySortDirections & 1u;
  sortOrder = descendingTabs & 1 ? library::SortOrder::DateAddedDesc : library::SortOrder::DateAddedAsc;
  // Pin the recent grid so the landing screen is a tappable cover shelf.
  if (recentViewSetting() != 1) {
    recentViewSetting() = 1;
    SETTINGS.saveToFile();
  }
  UiTabListActivity::onEnter();
  // v34: restore the lightweight session after the base class has reset the
  // per-tab ListNav slots, otherwise the remembered page/selection is cleared.
  restoreResidentSession();
  app.on(ACTION_SEARCH, &LibraryListActivity::searchActionTrampoline, this);
  app.on(ACTION_REBUILD, &LibraryListActivity::rebuildActionTrampoline, this);
  app.on(ACTION_BACK, &LibraryListActivity::backActionTrampoline, this);
  app.on(
      ACTION_VIEW,
      [](const fui::ActionEvent& event, void* context) {
        auto* self = static_cast<LibraryListActivity*>(context);
        if (event.value == libraryui::kPickSort) {
          self->openSortPicker();
          return;
        }
        if (event.value == libraryui::kReverseSort) {
          self->toggleSortDirection();
          return;
        }
        if (event.value == -3) {
          self->openFilterMenu();
          return;
        }
        if (event.value < 0) {
          RenderLock lock(*self);
          auto& nav = self->activeNav();
          nav.requestScroll((event.value == -1 ? -1 : 1) * nav.inputPageRows());
          self->requestUpdate();
          return;
        }
        if (event.value == 0) {
          self->toggleView();
          return;
        }
        const int target = (event.value - 1) * self->gridPageSize();
        if (target >= 0 && target < self->listCount()) self->moveRingTo(target + 1);
      },
      this);
  app.on(ACTION_HOME_CARD,
        [](const fui::ActionEvent& event, void* context) {
          auto* self = static_cast<LibraryListActivity*>(context);
          self->homeCardAction(event.value);
        },
        this);
  ensureGridBuffer();
  pendingCover.reserve(520);
  gridPath.reserve(520);
  gridFileName.reserve(256);

  restoreResidentLibrary();
  // v31: keep navigation responsive. When the retained index cannot be reused,
  // let render() schedule initializeLibrary() as idle work instead of doing
  // SD/index I/O on the UI task. The shell and loading notice paint first, and
  // the ready state arrives in the same frame budget as the cover work.
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

int LibraryListActivity::entryBookCount() const {
  if (libraryReady()) return listCount();
  // SD-dependent filters publish their count after the existing idle preparation.
  if (!(SETTINGS.libraryDisplay & libraryui::kFinished) || !query.empty() || facetFilter.active()) return -1;
  const auto& books = RECENT_BOOKS.getBooks();
  const int limit = std::min<int>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS);
  int count = 0;
  for (int n = 0; n < limit; ++n) count += libraryui::acceptsFormat(books[n].path, SETTINGS.libraryFileTypes);
  return count;
}

bool LibraryListActivity::restoreResidentLibrary() {
  // v34: any Library entry may reuse the retained browse snapshot. Previously
  // this fast path was limited to the Finished filter, so the ordinary cover
  // grid always had to run the Shell -> Preparing -> Ready idle preparation.
  const uint32_t revision = library::libraryContentRevision();
  if (index.openRetained(library::libraryIndexPath(), revision) &&
      index.header().metadataEnabled == (SETTINGS.libraryUseMetadata != 0) &&
      index.header().reserved[0] == content::VISIBILITY_VERSION) {
    degraded = index.ranksDegraded();
    resolvePinned();
    applyFilter();
    const int count = listCount();
    auto& nav = activeNav();
    const int ring = nav.selected.load();
    if (count <= 0)
      nav.requestSelection(0);
    else if (ring > count)
      nav.requestSelection(count);
    entryPhase = EntryPhase::Ready;
    LOG_DBG("LIB", "entry retained ready=%d revision=%u", count, revision);
    return true;
  }
  index.close();
  return false;
}

void LibraryListActivity::initializeLibrary() {
  const auto started = millis();
  // Recent is backed by the resident store. Prune before opening the index so
  // its persistence write never overlaps the long-lived index reader.
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();

  // Rebuild when the index is missing, invalid, or was built with the other
  // metadata mode. Otherwise entering the screen stays instant.
  const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
  const bool rebuildNeeded = library::isLibraryIndexDirty() || !index.open(library::libraryIndexPath()) ||
                             index.header().metadataEnabled != readMetadata ||
                             index.header().reserved[0] != content::VISIBILITY_VERSION;
  if (rebuildNeeded) {
    closeIndex();

    rebuildIndex();
    if (!openIndexForBrowsing()) LOG_ERR("LIB", "cannot open library index");
  }
  degraded = index.isOpen() && index.ranksDegraded();
  if (index.isOpen() && index.dedupDegraded()) {
    LOG_ERR("LIB", "index was built without duplicate detection");
  }
  if (index.canReuseBrowseCache(library::libraryContentRevision()))
    index.cacheForBrowsing(nullptr, library::libraryContentRevision());
  resolvePinned();
  applyFilter();
  const int count = listCount();
  auto& nav = activeNav();
  const int ring = nav.selected.load();
  if (count <= 0)
    nav.requestSelection(0);
  else if (ring > count)
    nav.requestSelection(count);
  LOG_DBG("LIB", "entry prepare=%lu ms count=%d", millis() - started, count);
  entryPhase = EntryPhase::Ready;
  requestUpdate(true);
}

void LibraryListActivity::closeIndex(const bool keepFacets) {
  prefetchCancelled = true;
  gridCoverBitmap.setMemorySource(nullptr, 0);
  coverPrefetch.release();
  preparedCover.release();
  prefetchFirst = -1;
  prefetchSlot = 0;
  // v36: a suspended Library resumes with the same facet filter, so keep its
  // resolved labels; normal exits still release the cache.
  if (!keepFacets) facetChoices.clear();
  index.retainBrowseCache(library::libraryContentRevision());
  index.close();
}

bool LibraryListActivity::openIndexForBrowsing() {
  if (!index.open(library::libraryIndexPath())) return false;
  const auto revision = library::libraryContentRevision();
  // Confirmation returns must not pay for a cold snapshot when retention was unavailable.
  if (index.canReuseBrowseCache(revision)) index.cacheForBrowsing(nullptr, revision);
  return true;
}

void LibraryListActivity::onExit() {
  saveResidentSession();
  homecover::cancelScenePack();
  closeIndex();
  facetChoices.deactivate();
  gridCoverFile.close();
  Activity::onExit();
  gridCoverBitmap.setReadAheadBuffer(nullptr, 0);
  gridCache.reset();
}

bool LibraryListActivity::canParkForNavigation() const {
  // v37: gate parking on the CURRENT state only. A fully painted Books grid is
  // worth keeping; a half-prepared one would still need the slow path after
  // resume. This deliberately does NOT consult the retained* stamps — those
  // are written by onSuspend() and were still zero at v36's leave-time check,
  // which is why v36 never parked anything.
  return libraryReady() && view == View::Books && gridCacheValid && gridCache &&
         coverPresentation.load() == CoverPresentation::Complete;
}

bool LibraryListActivity::retainedStateValid() const {
  // v37: decide whether the PARKED page may be reused. Only checks that really
  // change what the painted grid shows. Dropped from v36's list:
  //   - artRevision: Home calls invalidateScenes() on every cover load, so the
  //     stamp never survived a Home->Library round trip and forced a rebuild.
  //   - resource/mediaRevision: opening a book or a thumbnail write bumps
  //     these even though the grid content is unchanged.
  //   - PSRAM headroom: the reader frees its own buffers; a low reading here
  //     discarded a perfectly good cached page.
  if (!canParkForNavigation()) return false;
  if (retainedContentRevision != library::libraryContentRevision() ||
      retainedPreferences != preferences() || retainedLayout != SETTINGS.libraryLayout ||
      retainedSortMethod != SETTINGS.librarySortMethod || retainedSortDirections != SETTINGS.librarySortDirections ||
      retainedInverted != static_cast<uint8_t>(SETTINGS.screenInverted != 0) ||
      retainedLanguage != static_cast<uint8_t>(I18N.getLanguage()))
    return false;
  return true;
}

void LibraryListActivity::onSuspend() {
  saveResidentSession();
  const uint32_t revision = library::libraryContentRevision();
  homecover::cancelScenePack();
  prefetchCancelled = true;
  coverWorkRequested = false;
  coverAttempts = 0;
  gridCoverFile.close();
  gridCoverBitmap.setReadAheadBuffer(nullptr, 0);
  // closeIndex(true) retains the browse snapshot and closes the SD handle, but
  // keeps resolved facet labels because the resumed page has the same filter.
  closeIndex(true);
  retainedContentRevision = revision;
  retainedResourceRevision = Storage.resourceRevision();
  retainedMediaRevision = Storage.mediaRevision();
  retainedArtRevision = homecover::sceneRevision();
  retainedPreferences = preferences();
  retainedLayout = SETTINGS.libraryLayout;
  retainedSortMethod = SETTINGS.librarySortMethod;
  retainedSortDirections = SETTINGS.librarySortDirections;
  retainedInverted = static_cast<uint8_t>(SETTINGS.screenInverted != 0);
  retainedLanguage = static_cast<uint8_t>(I18N.getLanguage());
  sessionRestored = true;
  LOG_DBG("LIB", "suspended warm page: prepare=%lu ms", millis() - entryStartedAt);
  Activity::onExit();
}

void LibraryListActivity::onResume() {
  entryStartedAt = millis();
  RenderLock lock(*this);
  Activity::onEnter();
  // Re-arm the panel reveal gate and rebind theme/layout without clearing
  // tabNavs, actions, strings or the completed grid cache.
  resetUi();
  const uint32_t revision = library::libraryContentRevision();
  // v37: the painted grid cache and session are still owned by this instance.
  // Reuse them on EVERY return unless the content or a display setting really
  // changed (retainedStateValid()). The index handle is a cheap re-open from
  // the on-card index file: prefer the retained in-RAM snapshot, but if the
  // storage/media revision moved while we were away (Home/reader activity),
  // fall back to a normal open instead of throwing away the painted grid.
  bool warm = retainedStateValid() && revision == retainedContentRevision;
  if (warm) {
    bool indexReady = index.openRetained(library::libraryIndexPath(), revision);
    if (!indexReady) indexReady = openIndexForBrowsing();
    warm = indexReady && index.header().metadataEnabled == (SETTINGS.libraryUseMetadata != 0) &&
           index.header().reserved[0] == content::VISIBILITY_VERSION;
    if (warm) {
      degraded = index.ranksDegraded();
      entryPhase = EntryPhase::Ready;
    }
  }
  if (!warm) {
    LOG_INF("LIB", "warm resume unavailable; rebuilding Library page");
    entryPhase = EntryPhase::Shell;
    coverPresentation = CoverPresentation::Unannounced;
    gridCacheValid = false;
  }
  presentationPending = true;
  sessionRestored = true;
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

bool LibraryListActivity::rebuildIndex() {
  library::LibraryIndexFile::releaseRetainedBrowseCache();
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0);
  if (!ok) {
    LOG_ERR("LIB", "index build failed");
    return false;
  }
  LOG_INF("LIB", "reconciled: %u unchanged, %u added, %u renamed, %u removed, %u enriched (%u dup, %u unreadable)",
          static_cast<unsigned>(stats.unchanged), static_cast<unsigned>(stats.added),
          static_cast<unsigned>(stats.renamed), static_cast<unsigned>(stats.removed),
          static_cast<unsigned>(stats.enriched), static_cast<unsigned>(stats.duplicatesDropped),
          static_cast<unsigned>(stats.unreadableSkipped));
  if (stats.dedupDegraded) LOG_ERR("LIB", "rebuild completed without duplicate detection");
  return true;
}

void LibraryListActivity::swallowHeldReleases() {
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
}

int LibraryListActivity::selectedEntry() const {
  const int entry = ringPos() - 1;
  return entry < 0 ? 0 : entry;
}

// Recently opened retains store rows even when the card index omitted them.
int LibraryListActivity::pinnedCount() const {
  if (activeTabIndex != RECENT_TAB || resultMapped()) return 0;
  return pinnedTotal;
}

int LibraryListActivity::storeIndexFor(int entry) const {
  if (resultMapped()) {
    if (entry < 0 || entry >= filteredCount || !filtered) return -1;
    return (filtered[entry] & 0x8000) ? filtered[entry] & 0x7fff : -1;
  }
  // v46: in the recent landing grid every row is a library-index position
  // (see bookRowCount()). Resolving it as a RECENT_BOOKS pin would hide the
  // rest of the card and walk past the short recent list, so take the index
  // path for all of them.
  if (isRecentSort(sortOrder)) return -1;
  const int pinned = pinnedCount();
  if (!pinned || entry < 0) return -1;
  const int fullCount = pinned;
  const bool ascending = sortOrder == library::SortOrder::RecentAsc || sortOrder == library::SortOrder::DateAddedAsc;
  const int position = ascending ? fullCount - 1 - entry : entry;
  return position >= 0 && position < pinned ? position : -1;
}

void LibraryListActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal = static_cast<uint8_t>(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));
  pinnedRowsReady = false;
  for (int i = 0; i < pinnedTotal; i++) pinnedAscRows[i] = 0xFFFF;
  if (isRecentSort(sortOrder) && !resultMapped()) {
    refreshOverlap();
    return;
  }
  index.cacheForBrowsing([] { delay(1); }, library::libraryContentRevision());
  if (pinnedTotal > 0 && index.isOpen()) {
    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];
    for (int i = 0; i < pinnedTotal; i++) {
      const std::string& path = books[static_cast<size_t>(i)].path;
      identities[i].pathHash = library::clixPathHash(path.data(), path.size());
      // Size is only a lookup prefilter; 0 (stat failed, e.g. the index handle
      // is the card's one open reader) falls back to hash-only matching.
      identities[i].fileSize = 0;
      if (!index.hasBrowseCache()) {
        HalFile file;
        if (Storage.openFileForRead("LIB", path.c_str(), file))
          identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
    }
    if (!index.recentRowsFor(identities, pinnedTotal, pinnedAscRows)) {
      // Without the match the overlay would duplicate every pinned book that is
      // also in the index; better to drop the pins than to show doubles.
      LOG_ERR("LIB", "recent-book lookup failed; overlay disabled");
      for (int n = 0; n < pinnedTotal; ++n) pinnedAscRows[n] = 0xffff;
    }
  }
  refreshOverlap();
  pinnedRowsReady = true;
}

void LibraryListActivity::refreshOverlap() {
  windowTop = -1;
  invalidateGrid();
  overlapCount = 0;
  const int total = static_cast<int>(index.bookCount());
  for (int i = 0; i < pinnedTotal; i++) {
    if (pinnedAscRows[i] == 0xFFFF || pinnedAscRows[i] >= total) continue;
    const uint16_t row =
        isDescending(sortOrder) ? static_cast<uint16_t>(total - 1 - pinnedAscRows[i]) : pinnedAscRows[i];
    overlapRows[overlapCount++] = row;
  }
  std::sort(overlapRows, overlapRows + overlapCount);
}

void LibraryListActivity::openSelectedBook() {
  RenderLock lock;
  std::string path;
  const int store = storeIndexFor(selectedEntry());
  if (store >= 0) {
    const auto& books = RECENT_BOOKS.getBooks();
    if (store >= static_cast<int>(books.size())) return;
    path = books[static_cast<size_t>(store)].path;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(selectedEntry())));
    if (ordinal == 0xFFFF) return;

    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
      LOG_ERR("LIB", "cannot resolve path for row %d", selectedEntry());
      return;
    }
  }
  lock.unlock();
  openBookByPath(path);
}

// Shared by row activation and the options menu: the reader screen this opens
// has its own surfaces; a lingering tap flash would gray an unrelated element
// there. The index handle is released first — on hardware only one reader can
// hold a file open at a time, and the reader is about to open files of its own.
void LibraryListActivity::openBookByPath(const std::string& path) {
  RenderLock lock;
  app.clearTapFlash();
  closeIndex();
  onSelectBook(path);
}

void LibraryListActivity::activateIndex(const int index) {
  if (!libraryReady()) return;
  if (view == View::Home) {
    if (index >= 0 && index < kHomeSlots + 4) homeCardAction(index);
    return;
  }
  if (gridView() && coverPresentation != CoverPresentation::Complete) return;
  if (view == View::Categories) {
    static constexpr library::Facet facets[] = {library::Facet::Genre, library::Facet::Series,
                                                library::Facet::AuthorFirst, library::Facet::Author,
                                                library::Facet::TitleInitial};
    if (index >= 0 && index < 5) openFacetPicker(facets[descendingTabs & 2 ? 4 - index : index]);
    return;
  }
  if (view == View::Facets) {
    chooseFacet(index);
    return;
  }
  if (view == View::Settings) {
    activatePreference(index);
    return;
  }
  if (groupsCollapsed) {
    expandGroup(index);
  } else {
    openSelectedBook();
  }
}

// Row long-press prompts delete wherever grouping does not own the gesture:
// an active search is already a flat list the reader narrowed down on purpose
// ("find it, hold it, delete it"). Unfiltered Title/Author lists keep
// collapse-to-groups. The Recent shelf always opens the row options menu.
bool LibraryListActivity::deleteEligible() const { return !groupsCollapsed && (filtering() || !groupable()); }

void LibraryListActivity::onRowLongPress(const int index) {
  if (view != View::Books) return;
  if (isRecentSort(sortOrder) || deleteEligible()) {
    showRecentBookOptions(index);
  } else if (!groupsCollapsed && groupable()) {
    collapseGroups(index);
  } else {
    activateIndex(index);
  }
}

// Recently opened retains its Open, Remove from recents, Delete and Refresh actions.
void LibraryListActivity::showRecentBookOptions(const int entry) {
  RenderLock lock;
  if (entry < 0 || entry >= listCount()) return;

  std::string path;
  std::string title;
  const int store = storeIndexFor(entry);
  const bool isStoreRow = store >= 0;
  if (isStoreRow) {
    const auto& books = RECENT_BOOKS.getBooks();
    if (store >= static_cast<int>(books.size())) return;
    path = books[static_cast<size_t>(store)].path;
    title = books[static_cast<size_t>(store)].title;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    library::ClixRecord record{};
    std::string author;
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path) ||
        !rowTextFor(entry, title, author)) {
      LOG_ERR("LIB", "cannot resolve Recent row %d", entry);
      return;
    }
  }

  bool favorite = false;
  if (!collections::isFavorite(path.c_str(), favorite)) {
    LOG_ERR("LIB", "Cannot read favorites");
    const char* confirm[] = {tr(STR_CONFIRM)};
    optionPopup.showMessage(tr(STR_COLLECTIONS), tr(STR_COLLECTION_FAILED), confirm, 1, 0, [](int) {});
    requestUpdate();
    return;
  }
  const char* favoriteLabel = favorite ? tr(STR_BOOK_UNFAVORITE) : tr(STR_BOOK_FAVORITE);
  const char* STORE_OPTIONS[] = {tr(STR_OPEN),  tr(STR_REMOVE_FROM_RECENTS), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD),
                                 favoriteLabel, tr(STR_COLLECTION_ADD)};
  const char* INDEX_OPTIONS[] = {tr(STR_OPEN), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD), favoriteLabel,
                                 tr(STR_COLLECTION_ADD)};
  app.clearTapFlash();
  optionPopup.show(tr(STR_LIBRARY), title.c_str(), isStoreRow ? STORE_OPTIONS : INDEX_OPTIONS, isStoreRow ? 6 : 5, -1,
                   [this, path, title, isStoreRow, favorite](const int choice) {
                     swallowHeldReleases();
                     if (choice == (isStoreRow ? 4 : 3)) {
                       RenderLock lock(*this);
                       if (!collections::setFavorite(path.c_str(), !favorite)) {
                         LOG_ERR("LIB", "Favorite save failed");
                         const char* confirm[] = {tr(STR_CONFIRM)};
                         optionPopup.showMessage(tr(STR_COLLECTIONS), tr(STR_COLLECTION_FAILED), confirm, 1, 0,
                                                 [](int) {});
                       }
                       requestUpdate();
                       return;
                     }
                     if (choice == (isStoreRow ? 5 : 4)) {
                       openCollections(path);
                       return;
                     }
                     switch (choice) {
                       case 0:
                         openBookByPath(path);
                         break;
                       case 1:
                         if (isStoreRow) {
                           promptRemoveRecentBook(path, title);
                         } else {
                           promptDeleteBookByPath(path, title);
                         }
                         break;
                       case 2:
                         if (isStoreRow)
                           promptDeleteBookByPath(path, title);
                         else
                           promptRebuildIndex();
                         break;
                       case 3:
                         if (isStoreRow) promptRebuildIndex();
                         break;
                       default:
                         break;
                     }
                   });
  requestUpdate();
}

// Manual index refresh, same card discipline as the onEnter rebuild: the walk
// wants the card to itself, and the render task must not read the index (or
// the filter) around it.
void LibraryListActivity::promptRebuildIndex() {
  RenderLock lock(*this);
  GUI.drawLoadingScreen(renderer, tr(STR_LIBRARY_INITIAL_INDEX));
  closeIndex();
  rebuildIndex();
  if (!openIndexForBrowsing()) LOG_ERR("LIB", "cannot open library index");
  resetAfterRebuild();
  requestUpdate();
}

void LibraryListActivity::resetAfterRebuild() {
  degraded = index.isOpen() && index.ranksDegraded();
  homeCountsReady = false;
  // Sort positions, group starts, and pinned rows all point into the old order.
  resolvePinned();
  if (view == View::Facets) {
    view = View::Categories;
    facetChoices.deactivate();
    preferencesNav.reset();
  }
  applyFilter();
  auto& nav = activeNav();
  const int count = listCount();
  if (count == 0) {
    nav.selected = 0;
  } else if (nav.selected > count) {
    nav.selected = count;
  }
  nav.followOnBuild = true;
}

void LibraryListActivity::promptRemoveRecentBook(const std::string& path, const std::string& title) {
  RenderLock lock;
  const bool reopenIndex = index.isOpen();
  closeIndex();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: recent removal confirmation");
    if (reopenIndex && !openIndexForBrowsing()) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path, reopenIndex](const ActivityResult& result) {
    swallowHeldReleases();
    RenderLock resultLock;
    if (reopenIndex && !openIndexForBrowsing()) LOG_ERR("LIB", "cannot reopen library index");
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      resolvePinned();
      applyFilter();
      closeRouting();
      auto& nav = activeNav();
      const int count = listCount();
      if (count == 0) {
        nav.selected = 0;
      } else if (nav.selected > count) {
        nav.selected = count;
      }
      nav.followOnBuild = true;
    }
  });
}

void LibraryListActivity::promptDeleteBook(const int entry) {
  RenderLock lock;
  if (!index.isOpen() || entry < 0 || entry >= bookRowCount()) return;
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  if (ordinal == 0xFFFF) return;

  std::string path;
  library::ClixRecord record{};
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return;
  }
  std::string title;
  std::string author;
  rowTextFor(entry, title, author);
  lock.unlock();
  promptDeleteBookByPath(path, title);
}

void LibraryListActivity::promptDeleteBookByPath(const std::string& path, const std::string& title) {
  RenderLock lock;
  // The dialog and the delete both want the card; reopen when we resume.
  closeIndex();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE) + std::string("? "), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: delete confirmation");
    if (!openIndexForBrowsing()) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    {
      // Same lock rationale as onEnter: the walk wants the card to itself, and
      // the render task must not read the index (or the filter) around the
      // rebuild.
      RenderLock lock(*this);
      if (!result.isCancelled) {
        LOG_DBG("LIB", "deleting %s", path.c_str());
        if (!removeBookFile(path)) LOG_ERR("LIB", "cannot delete %s", path.c_str());
        if (RECENT_BOOKS.removeByPath(path)) RECENT_BOOKS.saveToFile();
        GUI.drawLoadingScreen(renderer, tr(STR_LIBRARY_INITIAL_INDEX));
        rebuildIndex();
      }
      if (!openIndexForBrowsing()) LOG_ERR("LIB", "cannot reopen library index");
      if (!result.isCancelled) {
        resetAfterRebuild();
      }
    }
    if (!result.isCancelled) {
      closeRouting();
      requestUpdate();
    }
  });
}

void LibraryListActivity::openSearch() {
  app.clearTapFlash();
  // No key filtering here on purpose. Greying out the letters that lead nowhere
  // was built, tested on device and removed: a letter you can see but cannot
  // reach reads as a broken keyboard, and the eye keeps returning to it.
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("LIB", "OOM: search keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    RenderLock lock;
    query = std::get<KeyboardResult>(result.data).text;
    applyFilter();
    auto& nav = activeNav();
    if (filtering() && filteredCount == 0 && !degraded) {
      // Up from the tab bar reopens Search even with no results.
      nav.selected = 0;
    } else {
      // A non-empty result belongs to the list: land on
      // its first surviving row, not on the strip.
      nav.selected = 1;
    }
    nav.top = 0;
    requestUpdate();
  });
}

libraryui::Preferences LibraryListActivity::preferences() const {
  return {SETTINGS.libraryUseMetadata != 0, expandedListSetting() != 0, recentViewSetting() == 1,
          SETTINGS.libraryDisplay, SETTINGS.libraryFileTypes};
}
fui::ListNav& LibraryListActivity::activeNav() {
  if (view == View::Home) return homeNav;
  return view != View::Books ? preferencesNav : UiTabListActivity::activeNav();
}
void LibraryListActivity::onRowAction(const fui::ActionEvent& event) {
  if (!libraryReady() || (gridView() && coverPresentation != CoverPresentation::Complete)) return;
  if (view != View::Books)
    UiListActivity::onRowAction(event);
  else
    UiTabListActivity::onRowAction(event);
}
void LibraryListActivity::savePreferences(libraryui::Preferences value) {
  RenderLock lock;
  const auto before = preferences();
  if (before == value) return;
  auto assign = [this](libraryui::Preferences p) {
    SETTINGS.libraryUseMetadata = p.metadata;
    expandedListSetting() = p.expanded;
    recentViewSetting() = p.grid;
    SETTINGS.libraryDisplay = p.display;
    SETTINGS.libraryFileTypes = p.formats;
  };
  assign(value);
  if (!SETTINGS.saveToFile()) {
    assign(before);
    const char* options[] = {tr(STR_OK_BUTTON)};
    optionPopup.showMessage(tr(STR_LIBRARY_SETTINGS), tr(STR_LIBRARY_SAVE_FAILED), options, 1, 0,
                            [this](int) { requestUpdate(); });
  } else
    preferencesChanged = true;
  requestUpdate();
}
void LibraryListActivity::showPreferences() {
  RenderLock lock;
  closeRouting();
  settingsReturn = view == View::Facets ? View::Categories : view;
  view = View::Settings;
  preferencesNav.reset();
  resetUi();
  requestUpdate();
}
void LibraryListActivity::closePreferences() {
  RenderLock lock;
  closeRouting();
  view = settingsReturn;
  if (preferencesChanged) {
    GUI.drawLoadingScreen(renderer, tr(STR_LOADING));
    if (!index.isOpen() || index.header().metadataEnabled != (SETTINGS.libraryUseMetadata != 0)) {
      closeIndex();
      const bool rebuilt = rebuildIndex();
      const bool opened = openIndexForBrowsing();
      if (!rebuilt || !opened) {
        LOG_ERR("LIB", "Cannot update library after metadata change");
        view = View::Settings;
        const char* options[] = {tr(STR_OK_BUTTON)};
        optionPopup.showMessage(tr(STR_LIBRARY_SETTINGS), tr(STR_LIBRARY_REFRESH_FAILED), options, 1, 0,
                                [this](int) { requestUpdate(); });
        requestUpdate();
        return;
      }
      degraded = index.isOpen() && index.ranksDegraded();
      resolvePinned();
    }
    applyFilter();
    activeNav().reset();
    ensureGridBuffer();
    windowTop = -1;
    preferencesChanged = false;
  }
  resetUi();
  requestUpdate();
}
void LibraryListActivity::activatePreference(int row) {
  if (row < 0 || row >= int(libraryui::Preference::Count)) return;
  app.clearTapFlash();
  auto value = preferences();
  const auto preference = static_cast<libraryui::Preference>(row);
  switch (preference) {
    case libraryui::Preference::Metadata:
      value.metadata = !value.metadata;
      break;
    case libraryui::Preference::ListView:
    case libraryui::Preference::RecentView: {
      const bool list = preference == libraryui::Preference::ListView;
      const char* names[] = {list ? tr(STR_LIBRARY_COMPACT) : tr(STR_LIBRARY_LIST),
                             list ? tr(STR_LIBRARY_EXPANDED) : tr(STR_LIBRARY_GRID_VIEW)};
      optionPopup.show(list ? tr(STR_LIBRARY_LIST_VIEW) : tr(STR_LIBRARY_RECENT_VIEW), names, 2,
                       list ? value.expanded : value.grid, [this, list](int choice) {
                         auto next = preferences();
                         if (list)
                           next.expanded = choice == 1;
                         else
                           next.grid = choice == 1;
                         savePreferences(next);
                       });
      requestUpdate();
      return;
    }
    case libraryui::Preference::Finished:
      value.display ^= libraryui::kFinished;
      break;
    case libraryui::Preference::Series:
      value.display ^= libraryui::kSeries;
      break;
    case libraryui::Preference::Genre:
      value.display ^= libraryui::kGenre;
      break;
    case libraryui::Preference::Epub:
      value.formats ^= 1;
      break;
    case libraryui::Preference::Xtc:
      value.formats ^= 2;
      break;
    case libraryui::Preference::Text:
      value.formats ^= 4;
      break;
    case libraryui::Preference::Markdown:
      value.formats ^= 8;
      break;
    case libraryui::Preference::Count:
      return;
  }
  savePreferences(value);
}
void LibraryListActivity::buildPreferences(UiScreen& screen) {
  pixelui::FontScope fonts(uiTarget, renderer, I18N.getLanguage() != Language::EN);
  pixelui::Header heading;
  heading.title = tr(STR_LIBRARY_SETTINGS);
  heading.back = mappedInput.hasTouch();
  pixelui::header(screen.target(), screen.device(), heading);
  backui::publish(heading.back, pixelui::geometry(screen.device()).back);
  pixelui::begin(screen, mappedInput.hasTouch() ? 0 : UITheme::getInstance().getMetrics().buttonHintsHeight);
  fui::ListProps props;
  libraryui::preferenceRows(props, preferenceItems, preferences());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  fui::list(screen.frame(), screen.body(), props);
}

void LibraryListActivity::stepTab(const int direction) {
  selectTab((activeTabIndex + (direction > 0 ? 1 : -1) + 3) % 3, false);
}

void LibraryListActivity::onTabAction(const int index) {
  app.clearTapFlash();
  selectTab(index, true);
}

void LibraryListActivity::selectTab(const int index, const bool) {
  if (index < 0 || index > 2) return;
  if (index == 1) {
    openCollections();
    return;
  }
  if (index == 2) {
    showCategories();
    return;
  }
  RenderLock lock;
  const bool reuseRecent = isRecentSort(sortOrder) && !facetFilter.active() && query.empty() && !groupsCollapsed;
  closeRouting();
  view = View::Books;
  activeTabIndex = 0;
  sortOrder = descendingTabs & 1 ? library::SortOrder::DateAddedDesc : library::SortOrder::DateAddedAsc;
  facetChoices.deactivate();
  facetFilter = {};
  query.clear();
  headerSearchTitle.clear();
  if (!reuseRecent) applyFilter();
  activeNav().reset();
  resetUi();
  requestUpdate();
}

void LibraryListActivity::openCollections(const std::string& book) {
  RenderLock lock(*this);
  auto child = makeUniqueNoThrow<CollectionsActivity>(renderer, mappedInput, book);
  if (!child) {
    LOG_ERR("LIB", "OOM: collections");
    return;
  }
  closeRouting();
  startActivityForResult(std::move(child), [this](const ActivityResult& result) {
    RenderLock lock(*this);
    swallowHeldReleases();
    const auto* selection = std::get_if<MenuResult>(&result.data);
    if (selection && selection->action == collectionui::ReturnHome) {
      finish();
      return;
    }
    const int tab = selection && selection->action == 2 ? 2 : 0;
    lock.unlock();
    selectTab(tab, true);
  });
}

void LibraryListActivity::openSortPicker() { selectTab(activeTab(), true); }

void LibraryListActivity::openFilterMenu() {
  app.clearTapFlash();
  const char* names[] = {tr(STR_LIBRARY_SETTINGS), tr(STR_LIBRARY_REBUILD)};
  optionPopup.show(tr(STR_LIBRARY_MENU), names, 2, -1, [this](int choice) {
    if (choice == 0)
      pendingFilterMenu = PendingMenu::Settings;
    else if (choice == 1)
      pendingFilterMenu = PendingMenu::Rebuild;
  });
  requestUpdate();
}

uint16_t LibraryListActivity::facetOrdinal(int row) const {
  uint16_t value = 0xFFFF;
  if (facetChoices && row >= 0 && row < facetCount) {
    const int position = descendingTabs & 2 ? facetCount - 1 - row : row;
    std::memcpy(&value, facetChoices.get() + position * sizeof(value), sizeof(value));
  }
  return value;
}

void LibraryListActivity::openFacetPicker(library::Facet facet) {
  RenderLock lock;
  facetChoices.deactivate();
  facetCount = 0;
  facetKind = facet;
  const int total = index.bookCount();
  auto cached = facetChoices.activate(static_cast<int>(facet), size_t(total) * sizeof(uint16_t));
  if (cached == library::FacetCache::Result::Hit) {
    facetCount = facetChoices.count();
    closeRouting();
    view = View::Facets;
    preferencesNav.reset();
    resetUi();
    requestUpdate();
    LOG_DBG("LIB", "filter cache hit: %u choices", unsigned(facetCount));
    return;
  }
  if (cached == library::FacetCache::Result::Unavailable) {
    index.dropBrowseCache();
    cached = facetChoices.activate(static_cast<int>(facet), size_t(total) * sizeof(uint16_t));
  }
  if (cached == library::FacetCache::Result::Unavailable) {
    LOG_ERR("LIB", "OOM: %u-byte filter choices", unsigned(total * sizeof(uint16_t)));
    GUI.drawPopup(renderer, tr(STR_LIBRARY_SEARCH_UNAVAILABLE));
    return;
  }
  index.cacheForBrowsing([] { delay(1); });
  std::string prior, value, key;
  prior.reserve(256);
  value.reserve(256);
  key.reserve(256);
  bool first = true;
  for (int row = 0; row < total; ++row) {
    if ((row & 63) == 0) delay(1);
    const uint16_t ordinal = index.ordinalForRow(library::facetOrder(facet), row);
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !library::readFacet(index, record, facet, value)) {
      facetChoices.discardActive();
      facetCount = 0;
      LOG_ERR("LIB", "cannot read filter choices");
      GUI.drawPopup(renderer, tr(STR_LIBRARY_FILTER_UNAVAILABLE));
      return;
    }
    library::foldInto(value, key);
    if (first || key != prior) {
      std::memcpy(facetChoices.get() + facetCount * sizeof(ordinal), &ordinal, sizeof(ordinal));
      ++facetCount;
    }
    first = false;
    prior.swap(key);
  }
  facetChoices.commit(facetCount);
  closeRouting();
  view = View::Facets;
  preferencesNav.reset();
  resetUi();
  requestUpdate();
}

void LibraryListActivity::showCategories() {
  RenderLock lock;
  closeRouting();
  activeTabIndex = 2;
  headerSearchTitle.clear();
  view = View::Categories;
  facetChoices.deactivate();
  preferencesNav.reset();
  resetUi();
  requestUpdate();
}

void LibraryListActivity::chooseFacet(int row) {
  RenderLock lock;
  library::ClixRecord record{};
  std::string value;
  if (!index.readRecord(facetOrdinal(row), record) || !library::readFacet(index, record, facetKind, value)) return;
  facetFilter = {};
  auto& selected = facetFilter.forFacet(facetKind);
  selected.value = std::move(value);
  selected.enabled = true;
  query.clear();
  headerSearchTitle.clear();
  sortOrder = library::facetOrder(facetKind);
  if (descendingTabs & 2) sortOrder = static_cast<library::SortOrder>(static_cast<uint8_t>(sortOrder) ^ 1);
  view = View::Books;
  closeRouting();
  applyFilter();
  activeNav().reset();
  windowTop = -1;
  resetUi();
  requestUpdate();
}

void LibraryListActivity::buildFilterRows(UiScreen& screen) {
  static constexpr StrId categories[] = {StrId::STR_LIBRARY_GENRE, StrId::STR_LIBRARY_SERIES,
                                         StrId::STR_LIBRARY_AUTHOR_FIRST, StrId::STR_LIBRARY_AUTHOR_LAST,
                                         StrId::STR_LIBRARY_FIRST_LETTER};
  if (view == View::Facets) {
    const int category = facetKind == library::Facet::Genre         ? 0
                         : facetKind == library::Facet::Series      ? 1
                         : facetKind == library::Facet::AuthorFirst ? 2
                         : facetKind == library::Facet::Author      ? 3
                                                                    : 4;
    fui::TextStyle title;
    title.font = 0;
    title.bold = true;
    screen.target().text(screen.takeTop(36, 8), I18N.get(categories[category]), title);
  }
  fui::ListProps props;
  libraryui::filterCards(props, screen.target());
  props.count = listCount();
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.selectedIndex = -1;
  syncListViewport(screen, props);
  props.labelText.font = view == View::Facets ? 4 : 0;
  props.labelText.bold = false;
  props.selectedIndex = -1;
  const int first = props.topIndex;
  const int shown = std::min(9, std::max(0, listCount() - first));
  for (int n = 0; n < shown; ++n) {
    auto& item = preferenceItems[n];
    item = {};
    item.actionValue = first + n;
    item.value = ">";
    if (view == View::Categories)
      item.label = I18N.get(categories[descendingTabs & 2 ? 4 - first - n : first + n]);
    else {
      library::ClixRecord record{};
      auto& name = facetNames[n];
      if (!index.readRecord(facetOrdinal(first + n), record) || !library::readFacet(index, record, facetKind, name))
        name.clear();
      if (facetKind == library::Facet::Author && !name.empty()) {
        const auto space = name.find_last_of(' ');
        if (space != std::string::npos) name = name.substr(space + 1) + ", " + name.substr(0, space);
      }
      if (name.empty())
        name = facetKind == library::Facet::Series  ? tr(STR_LIBRARY_NO_SERIES)
               : facetKind == library::Facet::Genre ? tr(STR_LIBRARY_NO_GENRE)
                                                    : tr(STR_LIBRARY_UNKNOWN_AUTHOR);
      item.label = name.c_str();
    }
  }
  props.items = preferenceItems;
  props.itemsWindowFirst = first;
  props.itemsWindowCount = shown;
  libraryui::filterList(screen, props);
  if (!props.count) screen.centeredText(tr(STR_LIBRARY_EMPTY));
}

void LibraryListActivity::toggleSortDirection() {
  RenderLock lock;
  descendingTabs ^= activeTabIndex == 0 ? 1u : 2u;
  if (view == View::Books) {
    sortOrder = static_cast<library::SortOrder>(static_cast<uint8_t>(sortOrder) ^ 1);
    closeRouting();
    applyFilter();
    activeNav().reset();
    windowTop = -1;
    invalidateGrid();
  } else {
    preferencesNav.reset();
  }
  resetUi();
  requestUpdate();
}

int LibraryListActivity::tabCount() const { return 3; }

int LibraryListActivity::activeTab() const { return activeTabIndex; }

const char* LibraryListActivity::tabLabel(const int index) const {
  return index == 0 ? tr(STR_LIBRARY_TAB_RECENT) : index == 1 ? tr(STR_COLLECTIONS) : tr(STR_LIBRARY_FILTER);
}

fui::TabIndicator LibraryListActivity::tabIndicator(const int) const { return fui::TabIndicator::None; }

int LibraryListActivity::bookRowCount() const {
  if (resultMapped()) return int(filteredCount);
  // v46: the X4 Pro custom build locks the Library landing onto the recent
  // 3x3 cover grid, and DateAddedDesc is classified as a recent sort. Counting
  // pinnedCount() here meant the shelf only showed RECENT_BOOKS (recently
  // opened) -- after an SD reset that is one or two books even though the
  // library index holds every book on the card. Count the whole index instead;
  // storeIndexFor() is updated in step so these rows resolve through the index.
  if (isRecentSort(sortOrder)) return index.isOpen() ? static_cast<int>(index.bookCount()) : pinnedCount();
  return static_cast<int>(index.bookCount());
}

int LibraryListActivity::listCount() const {
  return view == View::Home      ? kHomeSlots + 4
         : view == View::Categories ? 5
         : view == View::Facets   ? facetCount
         : view == View::Settings ? int(libraryui::Preference::Count)
         : groupsCollapsed        ? static_cast<int>(groupCount)
                                  : bookRowCount();
}

// Store rows resolve through storeIndexFor(); other entries name index positions.
int LibraryListActivity::rowFor(const int entry) const {
  if (resultMapped()) {
    if (entry < 0 || entry >= static_cast<int>(filteredCount) || !filtered) return 0;
    return filtered[entry] & 0x8000 ? 0 : filtered[entry];
  }
  return entry;
}

bool LibraryListActivity::groupable() const { return !degraded && isGroupedOrder(sortOrder) && bookRowCount() > 0; }

uint32_t LibraryListActivity::titleInitialFor(const int entry) {
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) return 0;
  return library::foldedGroupInitial(std::string_view(record.fold, record.foldLen));
}

bool LibraryListActivity::buildGroupStarts() {
  const int count = bookRowCount();
  if (count <= 0) return false;
  if (groupCapacity < count) {
    auto starts = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(count));
    if (!starts) {
      LOG_ERR("LIB", "cannot allocate %u-byte group map", static_cast<unsigned>(count * sizeof(uint16_t)));
      return false;
    }
    groupStarts = std::move(starts);
    groupCapacity = static_cast<uint16_t>(count);
  }

  groupCount = 0;
  uint32_t previousInitial = 0;
  std::string previousAuthor;
  std::string title;
  std::string author;
  previousAuthor.reserve(128);
  title.reserve(128);
  author.reserve(128);
  for (int entry = 0; entry < count; entry++) {
    bool startsGroup = entry == 0;
    if (isAuthorSort(sortOrder) || isFacetSort(sortOrder)) {
      rowTextFor(entry, title, author);
      startsGroup = startsGroup || author != previousAuthor;
      previousAuthor = author;
    } else {
      const uint32_t initial = titleInitialFor(entry);
      startsGroup = startsGroup || initial != previousInitial;
      previousInitial = initial;
    }
    if (startsGroup) groupStarts[groupCount++] = static_cast<uint16_t>(entry);
  }
  LOG_DBG("LIB", "group map: %u groups, %u bytes", static_cast<unsigned>(groupCount),
          static_cast<unsigned>(groupCapacity * sizeof(uint16_t)));
  return groupCount > 0;
}

int LibraryListActivity::groupForBook(const int bookEntry) const {
  int group = 0;
  while (group + 1 < groupCount && groupStarts[group + 1] <= bookEntry) group++;
  return group;
}

bool LibraryListActivity::collapseGroups(const int bookEntry) {
  RenderLock lock;
  windowTop = -1;
  invalidateGrid();
  if (!groupable() || !buildGroupStarts()) return false;
  expandedNav = activeNav();
  groupsCollapsed = true;
  auto& nav = activeNav();
  nav.reset(groupForBook(bookEntry) + 1);
  requestUpdate();
  return true;
}

void LibraryListActivity::expandGroup(const int groupEntry) {
  RenderLock lock;
  windowTop = -1;
  invalidateGrid();
  if (!groupsCollapsed || groupEntry < 0 || groupEntry >= groupCount) return;
  const int bookEntry = groupStarts[groupEntry];
  groupsCollapsed = false;
  activeNav() = expandedNav;
  auto& nav = activeNav();
  nav.selected = bookEntry + 1;
  nav.top = bookEntry;
  nav.followOnBuild = true;
  requestUpdate();
}

void LibraryListActivity::restoreExpandedList() {
  RenderLock lock;
  windowTop = -1;
  invalidateGrid();
  if (!groupsCollapsed) return;
  groupsCollapsed = false;
  activeNav() = expandedNav;
  requestUpdate();
}

// One checked result slot per candidate, reused while paging. Hiding finished
// books additionally builds a temporary completion lookup from the journal.
void LibraryListActivity::applyFilter() {
  windowTop = -1;
  invalidateGrid();
  groupsCollapsed = false;
  groupCount = 0;
  filtered.reset();
  filteredCount = 0;
  filterFailed = false;
  // The header shows the active query in place of the screen title, so the
  // reader can see what narrowed the list without reopening the keyboard.
  headerSearchTitle = query.empty() ? std::string() : "“" + query + "”";
  if (!resultMapped()) return;
  index.cacheForBrowsing([] { delay(1); }, library::libraryContentRevision());
  if (!pinnedRowsReady) resolvePinned();
  if (!SETTINGS.libraryFileTypes) return;

  const std::string needle = library::fold(query);
  const int total = static_cast<int>(index.bookCount());
  // v46: search/filter over the full index, matching the recent grid's new
  // full-card contents.
  const int capacity = total;
  if (capacity <= 0) return;

  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(capacity));
  if (!matches) {
    index.dropBrowseCache();
    matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(capacity));
  }
  if (!matches) {
    LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(capacity * sizeof(uint16_t)));
    filterFailed = true;
    return;
  }

  uint16_t matchCount = 0;
  std::string author;
  author.reserve(256);
  std::string path;
  path.reserve(520);
  std::unique_ptr<libraryui::FinishedBooks> finished;
  if (!(SETTINGS.libraryDisplay & libraryui::kFinished)) {
    // v35: keep the browse snapshot alive. Dropping it here destroyed the
    // retained cache taken by openRetained(), so the next Library entry had to
    // rebuild from SD and the current filter also read every record from SD.
    finished = makeUniqueNoThrow<libraryui::FinishedBooks>();
    if (!finished || !finished->begin()) {
      LOG_ERR("LIB", "Finished-book filter unavailable");
      filterFailed = true;
      return;
    }
    if (finished->empty()) finished.reset();
  }
  HalMemory::PsramBuffer folders;
  const size_t folderCount = index.header().folderCount;
  if (finished && !isRecentSort(sortOrder)) {
    if (folderCount > library::CLIX_MAX_RECORDS ||
        !(folders = HalMemory::allocatePsram(folderCount * sizeof(uint32_t))) ||
        !index.readFolderOffsets(reinterpret_cast<uint32_t*>(folders.get()), folderCount, [] { delay(1); })) {
      LOG_ERR("LIB", "Finished-book folder lookup unavailable");
      filterFailed = true;
      return;
    }
  }
  const auto accept = [&](int row) {
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) {
      filterFailed = true;
      return;
    }
    if (!index.readName(record, author)) {
      filterFailed = true;
      return;
    }
    if (!libraryui::acceptsFormat(author, SETTINGS.libraryFileTypes)) return;
    if (finished) {
      bool complete = false;
      if (!index.readFolder(record.folderId, reinterpret_cast<const uint32_t*>(folders.get()), folderCount, path)) {
        filterFailed = true;
        return;
      }
      if (path.empty() || path.back() != '/') path.push_back('/');
      path += author;
      if (!finished->contains(path, complete)) {
        filterFailed = true;
        return;
      }
      if (complete) return;
    }
    if (!facetFilter.matches(index, record, author)) {
      filterFailed |= index.ioFailed();
      return;
    }
    if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
      matches[matchCount++] = static_cast<uint16_t>(row);
      return;
    }
    author.clear();
    if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle))
      matches[matchCount++] = static_cast<uint16_t>(row);
    filterFailed |= index.ioFailed();
  };
  // v46: the recent grid now shows every indexed book, so search the whole
  // index here too (the old branch searched only the short RECENT_BOOKS list).
  for (int position = 0; position < total && !filterFailed; ++position) {
    if ((position & 63) == 0) delay(1);
    accept(position);
  }
  if (filterFailed) {
    LOG_ERR("LIB", "cannot read filter result");
    return;
  }
  filtered = std::move(matches);
  filteredCount = matchCount;
}

// Staged back-out, shared by the Back button, the header's back arrow and
// right swipes: clear the search, expand collapsed groups, return focus to the
// tabs, then leave for Home. v16: a right swipe passes allowHome=false so the
// last step only consumes the gesture at the landing grid. The physical Back
// button and the header arrow keep the original Home exit.
void LibraryListActivity::handleBackAction(bool allowHome) {
  if (!libraryReady()) {
    if (allowHome) onGoHome();
    return;
  }
  if (view == View::Home) {
    if (allowHome) onGoHome();
    return;
  }
  if (view == View::Settings) {
    closePreferences();
    return;
  }
  if (view == View::Facets) {
    showCategories();
    return;
  }
  if (view == View::Categories) {
    if (allowHome) onGoHome();
    else selectTab(0, false);
    return;
  }
  if (facetFilter.active()) {
    openFacetPicker(facetKind);
    return;
  }
  auto& nav = activeNav();
  if (filtering()) {
    RenderLock lock;
    query.clear();
    facetFilter = {};
    applyFilter();
    nav.selected = 0;
    nav.top = 0;
    requestUpdate();
  } else if (groupsCollapsed) {
    restoreExpandedList();
  } else if (!tabsFocused() && !degraded) {
    // Keep the current list and viewport while returning focus to the tabs.
    nav.selected = 0;
    requestUpdate();
  } else if (allowHome) {
    onGoHome();
  } else {
    // v16: the landing grid is the top of the Library page. A right swipe
    // stops here instead of switching to Home; only the nav bar or a normal
    // Back action leaves the page. Do not request a repaint for a no-op.
    return;
  }
}

void LibraryListActivity::searchActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSearch();
}

void LibraryListActivity::backActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->handleBackAction();
}

void LibraryListActivity::rebuildActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->promptRebuildIndex();
}

// Title and author for one entry, read straight from the index. Only ever
// called for rows about to be drawn, so at most a screenful of strings exists
// at once.
bool LibraryListActivity::rowTextFor(const int entry, std::string& title, std::string& author, std::string* fileName,
                                     uint64_t* bytes) {
  title.clear();
  author.clear();
  if (fileName) fileName->clear();
  if (bytes) *bytes = UINT64_MAX;
  const int store = storeIndexFor(entry);
  if (store >= 0) {
    const auto& books = RECENT_BOOKS.getBooks();
    if (store >= static_cast<int>(books.size())) return false;
    const auto& book = books[static_cast<size_t>(store)];
    title = book.title;
    author = book.author;
    if (fileName) *fileName = book.path;
    if (bytes) {
      auto file = Storage.open(book.path.c_str());
      if (file && !file.isDirectory()) *bytes = file.fileSize64();
    }
    return true;
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal != 0xFFFF && index.readRecord(ordinal, record)) {
    if (bytes) *bytes = record.fileSize;
    // The build already decided both fields — from the book's own metadata when
    // it has any, and with one spelling chosen per author across the library.
    // Re-parsing the name here would throw that away, and only works while the
    // name still looks like "Title - Author".
    if (!index.readAuthor(record, author)) author.clear();
    if (sortOrder == library::SortOrder::SeriesAsc || sortOrder == library::SortOrder::SeriesDesc) {
      if (!index.readSeries(record, author) || author.empty()) author = tr(STR_LIBRARY_NO_SERIES);
    } else if (sortOrder == library::SortOrder::GenreAsc || sortOrder == library::SortOrder::GenreDesc) {
      if (!index.readGenre(record, author) || author.empty()) author = tr(STR_LIBRARY_NO_GENRE);
    }

    // The stored title when the book gave one, the filename otherwise.
    if (!index.readTitle(record, title)) title.clear();
    if (title.empty() && !index.readName(record, title)) windowReadFailed = true;
    if (fileName && !index.readName(record, *fileName)) windowReadFailed = true;
    windowReadFailed |= index.ioFailed();
  } else {
    windowReadFailed = true;
  }
  if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

uint8_t& LibraryListActivity::recentViewSetting() const {
  return libraryui::layoutFromStored(SETTINGS.libraryLayout) == libraryui::Layout::Classic ? SETTINGS.libraryClassicGrid
                                                                                           : SETTINGS.libraryView;
}
uint8_t& LibraryListActivity::expandedListSetting() const {
  return libraryui::layoutFromStored(SETTINGS.libraryLayout) == libraryui::Layout::Classic
             ? SETTINGS.libraryClassicExpanded
             : SETTINGS.libraryExpandedList;
}
bool LibraryListActivity::gridView() const {
  return view == View::Books && recentViewSetting() == 1 && isRecentSort(sortOrder) && !groupsCollapsed;
}
void LibraryListActivity::toggleView() {
  RenderLock lock;
  closeRouting();
  auto& setting = recentViewSetting();
  const auto previous = setting;
  setting = setting == 1 ? 0 : 1;
  if (!SETTINGS.saveToFile()) {
    setting = previous;
    const char* options[] = {tr(STR_OK_BUTTON)};
    optionPopup.showMessage(tr(STR_LIBRARY_RECENT_VIEW), tr(STR_LIBRARY_SAVE_FAILED), options, 1, 0,
                            [this](int) { requestUpdate(); });
    requestUpdate();
    return;
  }
  ensureGridBuffer();
  invalidateGrid();
  activeNav().reset();
  pendingCover.clear();
  coverAttempts = 0;
  resetUi();
  requestUpdate();
}
void LibraryListActivity::ensureGridBuffer() {
  if (recentViewSetting() != 1 || gridCache) return;
  // A page-sized, bounded PSRAM cache survives selection changes; no internal-RAM fallback.
  gridCache = HalMemory::allocatePsram(GRID_CACHE_BYTES);
  if (!gridCache) LOG_ERR("LIB", "Cannot allocate %u-byte grid cache; drawing directly", unsigned(GRID_CACHE_BYTES));
}
void LibraryListActivity::invalidateGrid() {
  gridFirst = -1;
  coverPresentation = CoverPresentation::Unannounced;
  gridCacheValid = false;
  gridMissingCovers = 0;
  coverWorkRequested = false;
  coverAttempts = 0;
  pendingCover.clear();
  prefetchCancelled = true;
  nativeMissing = 0;
  prefetchFirst = -1;
  prefetchSlot = 0;
  prefetchFallbackHeight = false;
}
void LibraryListActivity::requestUpdate(const bool immediate) {
  prefetchCancelled = true;
  presentationPending = true;
  Activity::requestUpdate(immediate);
}
void LibraryListActivity::moveRingTo(const int ringIndex) {
  prefetchCancelled = true;
  presentationPending = true;
  UiTabListActivity::moveRingTo(ringIndex);
}
bool LibraryListActivity::loadPendingCover() {
  const int pageSize = gridPageSize();
  if (!gridView() || gridFirst != std::max(0, selectedEntry()) / pageSize * pageSize ||
      gridOrientation != static_cast<uint8_t>(renderer.getOrientation()) || !gridMissingCovers)
    return false;
  int slot = 0;
  while (!(gridMissingCovers & (1u << slot))) ++slot;
  gridMissingCovers &= ~(1u << slot);
  coverAttempts |= 1u << slot;
  const int entry = gridFirst + slot;
  pendingCover.clear();
  const int store = storeIndexFor(entry);
  if (store >= 0) {
    pendingCover = RECENT_BOOKS.getBooks()[store].path;
  } else {
    const auto ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    if (ordinal != 0xffff && index.readRecord(ordinal, gridRecord)) index.readPath(gridRecord, pendingCover);
  }
  if (FsHelpers::hasEpubExtension(pendingCover)) {
    // The render worker owns the parser; the input loop keeps sampling buttons.
    auto epub = makeUniqueNoThrow<Epub>(pendingCover, "/.crosspoint");
    if (epub)
      epub->generateThumbBmpFromSource(pendingCoverHeight);
    else
      LOG_ERR("LIB", "OOM: cover EPUB");
  } else if (FsHelpers::hasXtcExtension(pendingCover)) {
    auto xtc = makeUniqueNoThrow<Xtc>(pendingCover, "/.crosspoint", SETTINGS.xtcCoverRotation != 0);
    if (xtc && xtc->load())
      xtc->generateThumbBmp(pendingCoverHeight);
    else if (!xtc)
      LOG_ERR("LIB", "OOM: cover XTC");
  }
  pendingCover.clear();
  if (!gridMissingCovers) {
    gridCacheValid = false;
    requestUpdate();
  }
  return true;
}

void LibraryListActivity::prefetchNextCover() {
  const int pageSize = gridPageSize();
  const int count = listCount(), first = gridFirst + pageSize;
  if (!gridView() || gridFirst < 0 || gridFirst != std::max(0, selectedEntry()) / pageSize * pageSize ||
      gridMissingCovers || first >= count || gridCoverHeight <= 0 || prefetchCancelled)
    return;
  const auto revision = library::libraryContentRevision(), artRevision = homecover::sceneRevision();
  if (prefetchFirst != first || prefetchRevision != revision || prefetchArtRevision != artRevision) {
    const auto key = gridSceneKey(first, count, pageSize);
    if (!key) return;
    coverPrefetch.begin(key, revision, artRevision);
    prefetchSceneKey = key;
    prefetchFirst = first;
    prefetchRevision = revision;
    prefetchArtRevision = artRevision;
    prefetchSlot = 0;
    prefetchFallbackHeight = false;
    if (homecover::containsScene(gridArea, key, homecover::SceneKind::Library) ||
        homecover::prefetchLibraryScene(renderer, gridArea, key, &LibraryListActivity::continueCoverPreparation,
                                        this)) {
      prefetchSlot = pageSize;
      return;
    }
  }
  if (prefetchSlot >= pageSize || first + prefetchSlot >= count) return;
  const int entry = first + prefetchSlot;
  const int height = prefetchFallbackHeight ? gridPreparedCoverHeight : gridCoverHeight;
  if (!coverPrefetch.loading()) {
    if (const int store = storeIndexFor(entry); store >= 0) {
      gridPath = RECENT_BOOKS.getBooks()[store].path;
    } else {
      const auto ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
      if (ordinal == 0xffff || !index.readRecord(ordinal, gridRecord) || !index.readPath(gridRecord, gridPath)) {
        ++prefetchSlot;
        prefetchFallbackHeight = false;
        return;
      }
    }
    if (!FsHelpers::hasEpubExtension(gridPath) && !FsHelpers::hasXtcExtension(gridPath)) {
      ++prefetchSlot;
      prefetchFallbackHeight = false;
      return;
    }
    std::snprintf(pixelTitle, sizeof(pixelTitle), "/.crosspoint/%s_%lu/thumb_%s%d.bmp",
                  FsHelpers::hasXtcExtension(gridPath) ? "xtc" : "epub",
                  static_cast<unsigned long>(std::hash<std::string>{}(gridPath)),
                  FsHelpers::hasXtcExtension(gridPath) && SETTINGS.xtcCoverRotation ? "ccw3_" : "", height);
  }
  if (prefetchCancelled) return;
  const auto art = gridLayout.card(prefetchSlot)
                       .inset(fui::Insets{pixelui::kBorder, pixelui::kBorder, pixelui::kBorder, pixelui::kBorder});
  const auto nativeKey = libraryui::PreparedCoverCache::key(renderer, art);
  switch (coverPrefetch.load(prefetchSlot, height, pixelTitle, nativeKey,
                             renderer.getPackedRegionByteSize(art.x, art.y, art.width, art.height))) {
    case libraryui::CoverPrefetch::Result::Pending:
      return;
    case libraryui::CoverPrefetch::Result::Unavailable:
      if (!prefetchFallbackHeight && gridPreparedCoverHeight != gridCoverHeight) {
        prefetchFallbackHeight = true;
        return;
      }
      break;
    case libraryui::CoverPrefetch::Result::Ready:
      if (const auto bytes =
              coverPrefetch.find(prefetchSceneKey, revision, artRevision, prefetchSlot, height, nativeKey);
          bytes && !bytes.native) {
        gridCoverBitmap.setMemorySource(bytes.data, bytes.size);
        if (preparedCover.prepare(renderer, gridCoverBitmap, art, nativeKey, pixelTitle,
                                  &LibraryListActivity::continueCoverPreparation, this))
          coverPrefetch.promoteLast(prefetchSlot, height, nativeKey, preparedCover.preparedPixels(),
                                    renderer.getPackedRegionByteSize(art.x, art.y, art.width, art.height));
        gridCoverBitmap.setMemorySource(nullptr, 0);
      }
      break;
  }
  ++prefetchSlot;
  prefetchFallbackHeight = false;
  if (prefetchSlot == pageSize || first + prefetchSlot == count)
    LOG_DBG("LIB", "prefetched page=%d bytes=%u", first / pageSize + 1, unsigned(coverPrefetch.bytesUsed()));
}

bool LibraryListActivity::continueCoverPreparation(void* context) {
  auto& self = *static_cast<LibraryListActivity*>(context);
  return !self.prefetchCancelled && !self.presentationPending && activityManager.idleWorkIsCurrent(self) &&
         self.gridLibraryRevision == library::libraryContentRevision() &&
         self.gridSceneRevision == homecover::sceneRevision();
}

void LibraryListActivity::prepareVisibleCover() {
  if (!preparedCover.begin()) {
    nativeMissing = 0;
    return;
  }
  int slot = 0;
  while (slot < gridPageSize() && !(nativeMissing & (1u << slot))) ++slot;
  if (slot >= gridPageSize()) {
    nativeMissing = 0;
    return;
  }
  nativeMissing &= ~(1u << slot);
  const int entry = gridFirst + slot;
  if (const int store = storeIndexFor(entry); store >= 0)
    gridPath = RECENT_BOOKS.getBooks()[store].path;
  else {
    const auto ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    if (ordinal == 0xffff || !index.readRecord(ordinal, gridRecord) || !index.readPath(gridRecord, gridPath)) return;
  }
  if (!FsHelpers::hasEpubExtension(gridPath) && !FsHelpers::hasXtcExtension(gridPath)) return;
  const bool probe = nativeHeights[slot] == 0;
  int height = probe ? gridCoverHeight : nativeHeights[slot];
  const auto fileName = [&] {
    std::snprintf(pixelTitle, sizeof(pixelTitle), "/.crosspoint/%s_%lu/thumb_%s%d.bmp",
                  FsHelpers::hasXtcExtension(gridPath) ? "xtc" : "epub",
                  static_cast<unsigned long>(std::hash<std::string>{}(gridPath)),
                  FsHelpers::hasXtcExtension(gridPath) && SETTINGS.xtcCoverRotation ? "ccw3_" : "", height);
  };
  fileName();
  if (!continueCoverPreparation(this)) return;
  if (!Storage.openFileForRead("LIB", pixelTitle, gridCoverFile)) {
    if (!probe || height == gridPreparedCoverHeight) return;
    height = gridPreparedCoverHeight;
    fileName();
    if (!Storage.openFileForRead("LIB", pixelTitle, gridCoverFile)) return;
  }
  const auto art =
      gridLayout.card(slot).inset(fui::Insets{pixelui::kBorder, pixelui::kBorder, pixelui::kBorder, pixelui::kBorder});
  libraryui::PreparedCoverCache::Info info;
  if (probe && libraryui::PreparedCoverCache::inspect(
                   gridCoverFile, libraryui::PreparedCoverCache::key(renderer, art),
                   renderer.getPackedRegionByteSize(art.x, art.y, art.width, art.height), info)) {
    gridCoverFile.close();
    return;
  }
  preparedCover.prepare(renderer, gridCoverBitmap, art, libraryui::PreparedCoverCache::key(renderer, art), pixelTitle,
                        &LibraryListActivity::continueCoverPreparation, this);
  gridCoverFile.close();
}

bool LibraryListActivity::handleCustomInput() {
  if (!libraryReady()) {
    if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm))
      lockNextConfirmRelease = false;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      handleBackAction();
    } else {
      const auto routed = UiAppHost::routeTouch(mappedInput, true);
      if (routed.routed && app.invalidated()) requestUpdate();
      if (entryPhase == EntryPhase::Preparing) activityManager.requestIdleWork(*this);
    }
    return true;
  }
  if (pendingFilterMenu != PendingMenu::None) {
    const auto action = pendingFilterMenu;
    pendingFilterMenu = PendingMenu::None;
    switch (action) {
      case PendingMenu::Settings:
        showPreferences();
        break;
      case PendingMenu::Rebuild:
        promptRebuildIndex();
        break;
      case PendingMenu::None:
        break;
    }
    return true;
  }
  if (!optionPopup.isActive() && view != View::Facets) facetChoices.deactivate();
  int tapX = 0, tapY = 0;
  const bool touchNavigation =
      mappedInput.wasSwipe() != MappedInputManager::SwipeDir::None || mappedInput.wasScreenTapped(tapX, tapY);
  bool navigation = touchNavigation || mappedInput.wasScreenTouchPressed(tapX, tapY) ||
                    mappedInput.isScreenTouchHeld(tapX, tapY) || mappedInput.wasScreenTouchReleased();
  for (auto key :
       {MappedInputManager::Button::Back, MappedInputManager::Button::Confirm, MappedInputManager::Button::NavNext,
        MappedInputManager::Button::NavPrevious, MappedInputManager::Button::Left, MappedInputManager::Button::Right})
    navigation |= mappedInput.isPressed(key) || mappedInput.wasPressed(key) || mappedInput.wasReleased(key);
  if (navigation) {
    lastNavigationAt = millis();
    coverWorkRequested = false;
    prefetchCancelled = true;
  }
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;
  if (touchNavigation && buttonCursorVisible) {
    buttonCursorVisible = false;
    requestUpdate();
  }
  const auto idleMs = millis() - lastNavigationAt;
  if (!navigation && idleMs >= COVER_PREFETCH_IDLE_MS) {
    // Never wait for an e-ink refresh or thumbnail decode before reading input.
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock() && gridView() && !optionPopup.isActive() && !presentationPending && !coverWorkRequested) {
      if (gridMissingCovers && idleMs >= COVER_IDLE_MS) {
        coverWorkPaint = paintclock::counter();
        coverWorkRequested = true;
        Activity::requestUpdate();
      } else if (!gridMissingCovers && gridFirst >= 0 &&
                 (index.hasBrowseCache() || (isRecentSort(sortOrder) && !resultMapped())) &&
                 (homecover::scenePackPending() || preparedCover.writing() ||
                  (nativeMissing && preparedCover.enabled()) ||
                  (coverPrefetch.enabled() && gridFirst + gridPageSize() < listCount() &&
                   (prefetchFirst != gridFirst + gridPageSize() ||
                    prefetchRevision != library::libraryContentRevision() ||
                    prefetchArtRevision != homecover::sceneRevision() ||
                    (prefetchSlot < gridPageSize() && prefetchFirst + prefetchSlot < listCount()))))) {
        prefetchWorkPaint = paintclock::counter();
        prefetchCancelled = false;
        activityManager.requestIdleWork(*this);
      }
    }
  }
  // v16: horizontal swipes never switch nav pages and never jump straight to
  // Home. Inside the grid they page left/right; on the first page a right swipe
  // steps back through the normal staged Back chain (search -> groups -> tabs
  // -> parent), and a left swipe at the last page is simply consumed.
  if (gridView()) {
    const auto swipe = mappedInput.wasSwipe();
    if (!mappedInput.wasReleased(MappedInputManager::Button::Back) &&
        (swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right)) {
      const int pageSize = gridPageSize();
      const int page = std::max(0, selectedEntry()) / pageSize;
      const int next = std::clamp(page + (swipe == MappedInputManager::SwipeDir::Left ? 1 : -1), 0,
                                  std::max(0, (listCount() - 1) / pageSize));
      if (next != page) {
        moveRingTo(next * pageSize + 1);
        return true;
      }
      if (swipe == MappedInputManager::SwipeDir::Right) handleBackAction(false);
      return true;
    }
  } else if (mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Right) {
    handleBackAction(false);
    return true;
  }

  if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockNextConfirmRelease = false;
    return true;
  }
  if (lockNextBackRelease && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockNextBackRelease = false;
    return true;
  }

  return false;
}

bool LibraryListActivity::handleButtons() {
  if (view != View::Books) return UiListActivity::handleButtons();
  const int count = listCount();

  // Every hold action fires at the threshold, mid-hold, including the ones
  // that open a dialog (remove-recent, delete). The release that follows is
  // armed as suppressed by wasLongPressed() and consumed globally by
  // ActivityManager::loop() before any activity runs, so it cannot land in
  // the freshly opened confirmation and select its default.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (tabsFocused()) {
      if (!degraded) toggleSortDirection();
    } else if (isRecentSort(sortOrder)) {
      showRecentBookOptions(selectedEntry());
    } else if (deleteEligible()) {
      if (count > 0) promptDeleteBook(selectedEntry());
    } else if (!groupsCollapsed && groupable()) {
      collapseGroups(selectedEntry());
    } else {
      activateIndex(selectedEntry());
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (tabsFocused()) {
      openSortPicker();
      return true;
    }
    if (count > 0) activateIndex(selectedEntry());
    return true;
  }

  return false;
}

void LibraryListActivity::navigateButtons() {
  if (view != View::Books) {
    UiListActivity::navigateButtons();
    return;
  }
  const int count = listCount();
  buttonNavigator.onNext([this, count] {
    if (count <= 0) return;
    const int next = !buttonCursorVisible || tabsFocused() ? 1 : ringPos() % count + 1;
    buttonCursorVisible = true;
    moveRingTo(next);
  });
  buttonNavigator.onPrevious([this, count] {
    if (count <= 0) return;
    const int previous = !buttonCursorVisible || tabsFocused() ? 1 : ringPos() <= 1 ? count : ringPos() - 1;
    buttonCursorVisible = true;
    moveRingTo(previous);
  });
}

void LibraryListActivity::buildRows(UiScreen& screen) {
  invalidateGrid();
  auto& nav = activeNav();
  const int count = listCount();
  const bool grouped = false;
  const bool authorGrouped = (groupsCollapsed || grouped) && (isAuthorSort(sortOrder) || isFacetSort(sortOrder));

  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  uiTarget.setFont(4, toybox::kBookListFontId);
  libraryui::styleBookRows(props, screen.target());
  if (chrome::lightHeader) libraryui::lightRows(props);
  props.rowHeight = std::max(int(props.rowHeight), 2 * int(screen.target().lineHeight(4)) + 2 * props.rowPaddingY);

  props.rtl =
      I18N.getLanguage() == Language::AR || I18N.getLanguage() == Language::FA || I18N.getLanguage() == Language::HE;
  props.headerUnderline = false;
  syncTabListViewport(screen, props);
  if (!buttonCursorVisible) props.selectedIndex = -1;
  props.partialTrailingRow = false;

  // Keep one extra entry in the reusable window for a clipped trailing row.
  const size_t cap = std::min(MAX_VISIBLE_WINDOW, static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1);
  const int windowStart = static_cast<int>(props.topIndex);
  if (windowTop != windowStart || windowTotal != count || windowCapacity != cap || windowLight != chrome::lightHeader) {
    windowReadFailed = false;
    if (winTitles.size() < cap) winTitles.resize(cap);
    if (winAuthors.size() < cap) winAuthors.resize(cap);
    if (!groupsCollapsed && winHeaders.size() < cap) winHeaders.resize(cap);
    winItems.clear();
    if (winItems.capacity() < cap) winItems.reserve(cap);

    int rows = 0;
    int headers = 0;
    uint32_t previousInitial = 0;
    std::string rowFile;
    rowFile.reserve(128);
    for (int entry = windowStart; entry < count && rows < static_cast<int>(cap); entry++) {
      std::string& title = winTitles[static_cast<size_t>(rows)];
      std::string& author = winAuthors[static_cast<size_t>(rows)];
      fui::ListItem item;
      if (groupsCollapsed) {
        const int bookEntry = groupStarts[entry];
        if (authorGrouped) {
          rowTextFor(bookEntry, title, author);
          formatAuthorHeading(author, title);
        } else {
          formatInitialHeading(titleInitialFor(bookEntry), title);
        }
      } else {
        if (!rowTextFor(entry, title, author, &rowFile)) continue;
        uint32_t initial = 0;
        bool startsGroup = false;
        if (authorGrouped) {
          startsGroup = rows == 0 || author != winAuthors[static_cast<size_t>(rows - 1)];
        } else if (grouped) {
          initial = titleInitialFor(entry);
          startsGroup = rows == 0 || initial != previousInitial;
          previousInitial = initial;
        }
        if (startsGroup) {
          std::string& heading = winHeaders[static_cast<size_t>(headers++)];
          if (authorGrouped)
            formatAuthorHeading(author, heading);
          else
            formatInitialHeading(initial, heading);
          item.sectionHeading = heading.c_str();
        }
      }

      item.label = title.c_str();
      item.labelBold = groupsCollapsed && !chrome::lightHeader;
      // Group headings stay bare; every book row gets its file-type icon.
      if (!groupsCollapsed && !rowFile.empty()) {
        item.icon = listIconFor(UITheme::getFileIcon(rowFile), 32);
        const auto dot = rowFile.rfind('.'), slash = rowFile.find_last_of("/\\");
        author.clear();
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
          author.assign(rowFile, dot + 1, std::string::npos);
        item.value = author.c_str();
      }
      item.actionValue = static_cast<int16_t>(entry);
      winItems.push_back(item);
      rows++;
    }
    windowTop = windowReadFailed || index.ioFailed() ? -1 : windowStart;
    windowTotal = count;
    windowCapacity = cap;
    windowLight = chrome::lightHeader;
  }
  const int rows = static_cast<int>(winItems.size());

  bool unicode = I18N.getLanguage() != Language::EN;
  for (int n = 0; n < rows; ++n) {
    for (unsigned char c : winTitles[n]) unicode |= c >= 0x80;
    for (unsigned char c : winAuthors[n]) unicode |= c >= 0x80;
  }
  pixelui::bindFonts(uiTarget, renderer, unicode);
  uiTarget.setFont(4, toybox::kBookListFontId);

  props.items = winItems.data();
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  props.itemsWindowCount = static_cast<uint16_t>(winItems.size());
  pixelui::list(screen, props, false, grouped && !groupsCollapsed);
  const int next = nav.drawnRows;
  const auto body = screen.body();
  LOG_DBG("LIB", "page tab=%d top=%d full=%d loaded=%d body=%d..%d next=%d title=%s", activeTabIndex, windowStart,
          nav.drawnRows, rows, body.y, body.bottom(),
          next < rows ? winItems[static_cast<size_t>(next)].actionValue : -1,
          next < rows ? winItems[static_cast<size_t>(next)].label : "<none>");
  LOG_DBG("LIB", "page first=%d title=%s", rows > 0 ? winItems[0].actionValue : -1,
          rows > 0 ? winItems[0].label : "<none>");
}

int LibraryListActivity::gridPageSize() const {
  return libraryui::gridCapacity(renderer.getScreenWidth(), renderer.getScreenHeight());
}
uint64_t LibraryListActivity::gridSceneKey(int first, int count, int pageSize) {
  uint64_t key = 0x4c49424752494431ULL;
  const auto number = [&](uint64_t value) { key = (key ^ value) * 1099511628211ULL; };
  const auto pathKey = [&](const std::string& path) {
    number(path.size());
    for (unsigned char c : path) number(c);
  };
  number(first);
  number(count);
  number(pageSize);
  number(static_cast<uint8_t>(renderer.getOrientation()));
  number(SETTINGS.screenInverted);
  number(SETTINGS.xtcCoverRotation);
  for (int n = 0; n < pageSize && first + n < count; ++n) {
    const int entry = first + n;
    if (const int store = storeIndexFor(entry); store >= 0) {
      pathKey(RECENT_BOOKS.getBooks()[store].path);
    } else {
      const auto ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
      if (ordinal == 0xffff || !index.readRecord(ordinal, gridRecord) || !index.readPath(gridRecord, gridPath))
        return 0;
      pathKey(gridPath);
      number(gridRecord.fileSize);
      number(gridRecord.modificationTime);
    }
  }
  return key ? key : 1;
}

void LibraryListActivity::buildGrid(UiScreen& screen) {
  windowTop = -1;
  auto& nav = activeNav();
  const auto grid = libraryui::gridLayout(screen.device(), screen.body());
  gridLayout = grid;
  const int pageSize = grid.capacity();
  const int count = listCount(), first = std::max(0, selectedEntry()) / pageSize * pageSize;
  const auto area = grid.area;
  gridCoverHeight = grid.card(0).height - 2 * pixelui::kBorder;
  gridPreparedCoverHeight =
      libraryui::preparationCoverHeight(screen.device(), facetFilter.active(), libraryui::kFooterHeight);
  const int pages = std::max(1, (count + pageSize - 1) / pageSize);
  // v15: Library paging now matches the Apps page -- a row of dots with thin
  // left/right arrows, no numeric "1 / 3" counter. The pager sits just above
  // the shared nav bar; prev/next keep the same ACTION_GRID_PAGE routing.
  const int page = first / pageSize;
  // v31: align with the Apps grid's 44px pager band. grid.pager starts 52px
  // above the nav bar; adding 8 puts the dot centre at navTop-22, exactly where
  // ShelfScreen::buildGridMenu draws its dots, so switching pages no longer
  // makes the indicator jump vertically.
  const auto dotBand = fui::makeRect(grid.pager.x, grid.pager.y + 8, grid.pager.width, 44);
  const auto pagerInk = fui::Paint::solid(fui::Color::Black);
  const auto pagerFaint = fui::Paint::dither(fui::Color::LightGray);
  pageui::drawDots(screen.target(), fui::makeRect(dotBand.x + 44, dotBand.y, dotBand.width - 88, dotBand.height),
                   page + 1, pages);
  for (int direction : {-1, 1}) {
    const auto arrow =
        fui::makeRect(direction < 0 ? dotBand.x : dotBand.right() - 44, dotBand.y, 44, dotBand.height);
    const bool enabled = page + direction >= 0 && page + direction < pages;
    const int cx = arrow.x + arrow.width / 2, cy = arrow.y + arrow.height / 2;
    const auto paint = enabled ? pagerInk : pagerFaint;
    screen.target().line({int16_t(cx - direction * 4), int16_t(cy - 7)}, {int16_t(cx + direction * 4), int16_t(cy)},
                         2, paint);
    screen.target().line({int16_t(cx + direction * 4), int16_t(cy)}, {int16_t(cx - direction * 4), int16_t(cy + 7)},
                         2, paint);
    // ACTION_GRID_PAGE is ACTION_VIEW; its handler reads value as a 1-based
    // page (target = (value-1)*pageSize), so prev = page, next = page+2.
    if (enabled) screen.frame().hit(arrow, ACTION_GRID_PAGE, page + 1 + direction, fui::InputTouch);
  }
  nav.top = first;
  nav.visibleRows = nav.drawnRows = pageSize;
  nav.drawnCount = count;
  nav.followOnBuild = false;
  const auto orientation = static_cast<uint8_t>(renderer.getOrientation());
  const bool inverted = SETTINGS.screenInverted != 0;
  if (gridFirst != first || gridTotal != count || gridArea.x != area.x || gridArea.y != area.y ||
      gridArea.width != area.width || gridArea.height != area.height || gridOrientation != orientation ||
      gridInverted != inverted || gridLibraryRevision != library::libraryContentRevision() ||
      gridSceneRevision != homecover::sceneRevision()) {
    invalidateGrid();
    gridFirst = first;
    gridTotal = count;
    gridArea = area;
    gridOrientation = orientation;
    gridInverted = inverted;
    gridLibraryRevision = library::libraryContentRevision();
    gridSceneRevision = homecover::sceneRevision();
  }
  bool cached = gridCacheValid && gridCache &&
                renderer.copyBufferToRegion(area.x, area.y, area.width, area.height, gridCache.get(), GRID_CACHE_BYTES);
  uint64_t sceneKey = 0;
  if (!cached) {
    nativeMissing = 0;
    sceneKey = gridSceneKey(first, count, pageSize);
    // v34: a restored session is allowed to use the boot-local scene pack on
    // the first paint. A fresh entry still waits for the loading notice before
    // doing pack I/O.
    const bool allowScenePack = coverPresentation != CoverPresentation::Unannounced || sessionRestored;
    if (sceneKey && homecover::restoreScene(renderer, area, sceneKey, homecover::SceneKind::Library,
                                            allowScenePack)) {
      cached = true;
      gridMissingCovers = 0;
      nativeMissing = uint16_t((1u << std::min(pageSize, count - first)) - 1);
      std::fill(std::begin(nativeHeights), std::end(nativeHeights), 0);
      if (gridCache)
        gridCacheValid =
            renderer.copyRegionToBuffer(area.x, area.y, area.width, area.height, gridCache.get(), GRID_CACHE_BYTES);
    }
  }
  // v32: this is the first paint after entering Library. Cached thumbnails
  // (memory prefetch or already-decoded BMP on the card) are cheap enough to
  // draw now; only genuinely missing covers are deferred to idle work. The old
  // blanket defer showed placeholders and forced an extra full repaint before
  // any artwork appeared.
  const bool firstPaint = !cached && coverPresentation == CoverPresentation::Unannounced;
  bool coversDeferred = false;
  bool completeArtwork = true;
  int prefetchedCovers = 0;
  if (!cached) {
    gridCacheValid = false;
    gridMissingCovers = 0;
    windowReadFailed = false;
    if (winTitles.size() < 9) winTitles.resize(9);
    if (winAuthors.size() < 9) winAuthors.resize(9);
    // Borrow the invalid cache as a sequential BMP read buffer, then replace it with the finished grid.
    gridCoverBitmap.setReadAheadBuffer(gridCache.get(), gridCache ? 4096 : 0);
  }
  const auto cardFor = [&](int n) { return grid.card(n); };
  const auto ink = fui::Paint::solid(fui::Color::Black);
  for (int n = 0; n < pageSize && first + n < count; ++n) {
    const int entry = first + n;
    const auto card = cardFor(n);
    screen.frame().hit(card, ACTION_ROW, entry, fui::InputTouch | fui::InputLongPress);
    if (cached) continue;
    auto& title = winTitles[n];
    auto& author = winAuthors[n];
    auto& name = gridFileName;
    auto& path = gridPath;
    if (!rowTextFor(entry, title, author, &name)) {
      completeArtwork = false;
      continue;
    }
    if (const int store = storeIndexFor(entry); store >= 0)
      path = RECENT_BOOKS.getBooks()[store].path;
    else {
      const auto ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
      if (ordinal == 0xffff || !index.readRecord(ordinal, gridRecord) || !index.readPath(gridRecord, path)) {
        completeArtwork = false;
        continue;
      }
    }
    const auto art = card.inset(fui::Insets{pixelui::kBorder, pixelui::kBorder, pixelui::kBorder, pixelui::kBorder});
    libraryui::coverFrame(screen.target(), card);
    bool drawn = false;
    bool nativeDrawn = false;
    const bool coverCandidate = FsHelpers::hasEpubExtension(path) || FsHelpers::hasXtcExtension(path);
    if (coverCandidate) {
      auto* thumb = pixelTitle;
      const int heights[] = {art.height, libraryui::preparationCoverHeight(screen.device(), facetFilter.active(),
                                                                           libraryui::kFooterHeight)};
      for (const int cachedHeight : heights) {
        const auto nativeKey = libraryui::PreparedCoverCache::key(renderer, art);
        const auto bytes = coverPrefetch.find(sceneKey, library::libraryContentRevision(), homecover::sceneRevision(),
                                              n, cachedHeight, nativeKey);
        if (bytes) {
          if (bytes.native) {
            drawn = libraryui::PreparedCoverCache::canDraw(renderer, art) &&
                    renderer.copyPackedBufferToRegion(art.x, art.y, art.width, art.height, bytes.data, bytes.size);
            if (drawn) renderer.preserveImagePolarity(art.x, art.y, art.width, art.height);
            nativeDrawn = drawn;
          } else {
            // Memory-only prefetch: safe to draw even on the first paint.
            gridCoverBitmap.setMemorySource(bytes.data, bytes.size);
            if (gridCoverBitmap.parseHeaders() == BmpReaderError::Ok)
              drawn = GUI.drawCoverThumbFill(renderer, gridCoverBitmap, Rect{art.x, art.y, art.width, art.height});
            gridCoverBitmap.setMemorySource(nullptr, 0);
          }
          if (drawn) {
            nativeHeights[n] = cachedHeight;
            ++prefetchedCovers;
            break;
          }
        }
      }
      for (const int cachedHeight : heights) {
        if (drawn) break;
        std::snprintf(thumb, sizeof(pixelTitle), "/.crosspoint/%s_%lu/thumb_%s%d.bmp",
                      FsHelpers::hasXtcExtension(path) ? "xtc" : "epub",
                      static_cast<unsigned long>(std::hash<std::string>{}(path)),
                      FsHelpers::hasXtcExtension(path) && SETTINGS.xtcCoverRotation ? "ccw3_" : "", cachedHeight);
        // On the first paint only open files that already exist; a missing
        // thumbnail goes straight to the placeholder and idle preparation.
        if (firstPaint && !Storage.exists(thumb)) continue;
        const auto beforeOpen = libraryui::PreparedCoverCache::sourceStamp();
        if (!Storage.openFileForRead("LIB", thumb, gridCoverFile)) continue;
        nativeDrawn = preparedCover.load(gridCoverFile, renderer, art,
                                         libraryui::PreparedCoverCache::key(renderer, art), true, thumb, &beforeOpen);
        drawn = nativeDrawn;
        if (!drawn && gridCoverBitmap.parseHeaders() == BmpReaderError::Ok)
          drawn = GUI.drawCoverThumbFill(renderer, gridCoverBitmap, Rect{art.x, art.y, art.width, art.height});
        gridCoverFile.close();
        if (drawn) {
          nativeHeights[n] = cachedHeight;
          break;
        }
      }
      if (drawn && !nativeDrawn) nativeMissing |= 1u << n;
      if (!drawn) {
        if (firstPaint) {
          coversDeferred = true;
        } else if (!(coverAttempts & (1u << n))) {
          gridMissingCovers |= 1u << n;
          pendingCoverHeight = art.height;
        }
      }
    }
    if (!drawn && coverCandidate && (firstPaint || !(coverAttempts & (1u << n)))) {
      completeArtwork = false;
      GUI.drawCoverPlaceholder(renderer, Rect{card.x, card.y, card.width, card.height});
    } else if (!drawn) {
      completeArtwork = false;
      const auto icon = listIconFor(UITheme::getFileIcon(name), 32);
      const auto symbol = fui::makeRect(art.x + art.width / 4, art.y + 12, art.width / 2, art.height / 3);
      screen.target().bitmap(symbol, icon, fui::BitmapMode::Contain, ink);
      pixelui::copyCaps(pixelTitle, sizeof(pixelTitle), name.empty() ? title.c_str() : name.c_str());
      fui::TextStyle style;
      style.font = pixelui::kSmall;
      style.maxLines = 3;
      style.align = fui::TextAlign::Center;
      pixelui::fitLabel(screen.target(), pixelTitle, art.width - 16, style);
      screen.target().text(
          fui::makeRect(art.x + 8, symbol.bottom() + 8, art.width - 16, art.bottom() - symbol.bottom() - 12),
          pixelTitle, style);
    }
    // v9: overlay a small reading-progress bar at the bottom of every cover,
    // matching the NSReaderOS home cards. Painted before the scene/grid cache
    // snapshot so cached frames keep it.
    const int pct = loadBookProgress(path);
    if (pct >= 0 && card.width > 16) {
      const int barH = 5;
      const int barX = card.x + 4;
      const int barY = card.bottom() - barH - 4;
      const int barW = card.width - 8;
      renderer.fillRect(barX, barY, barW, barH, false);
      renderer.drawRect(barX, barY, barW, barH, true);
      if (barW > 2) renderer.fillRect(barX + 1, barY + 1, std::max(1, (barW - 2) * pct / 100), barH - 2, true);
    }
  }
  if (!cached && sceneKey && completeArtwork && !windowReadFailed && !index.ioFailed())
    homecover::storeScene(renderer, true);
  if (!cached && !coversDeferred && gridCache && !windowReadFailed && !index.ioFailed())
    gridCacheValid =
        renderer.copyRegionToBuffer(area.x, area.y, area.width, area.height, gridCache.get(), GRID_CACHE_BYTES);
  if (coversDeferred)
    coverPresentation = CoverPresentation::Notice;
  else
    coverPresentation = gridMissingCovers ? CoverPresentation::Loading : CoverPresentation::Complete;
  if (prefetchedCovers) LOG_DBG("LIB", "grid first=%d prefetched covers=%d", first, prefetchedCovers);
  const int selected = selectedEntry() - first;
  if (buttonCursorVisible && selected >= 0 && selected < std::min(pageSize, count - first)) {
    const auto card = cardFor(selected);
    screen.target().stroke(card.inset(fui::Insets{3, 3, 3, 3}), fui::Paint::solid(fui::Color::White), 8);
    screen.target().stroke(card.inset(fui::Insets{2, 2, 2, 2}), ink, 5);
  }
  if (coverPresentation == CoverPresentation::Notice || coverPresentation == CoverPresentation::Loading)
    libraryui::loadingNotice(screen.target(), area, tr(STR_LIBRARY_LOADING_COVERS));
}

void LibraryListActivity::formatInitialHeading(uint32_t initial, std::string& out) {
  out.clear();
  if (initial == 0) {
    out.push_back('#');
    return;
  }
  if (initial >= 'a' && initial <= 'z') initial -= 'a' - 'A';
  utf8AppendCodepoint(initial, out);
}

void LibraryListActivity::formatAuthorHeading(const std::string& author, std::string& out) const {
  out = author.empty() ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : author;
  if (author.empty() || isFacetSort(sortOrder) || sortOrder == library::SortOrder::AuthorFirstAsc ||
      sortOrder == library::SortOrder::AuthorFirstDesc)
    return;
  const size_t lastSpace = out.find_last_of(' ');
  if (lastSpace != std::string::npos && lastSpace + 1 < out.size()) {
    out = out.substr(lastSpace + 1) + ", " + out.substr(0, lastSpace);
  }
}

void LibraryListActivity::buildHeader(UiScreen& screen) {
  // v9 top-level Library tab: battery/clock strip only. The native back arrow
  // and "Library" title are gone; the search/refresh/view actions stay in the
  // same header band so the NeuInk grid keeps its controls.
  if (view == View::Books && gridView()) {
    const auto& metrics = UITheme::getInstance().getMetrics();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.batteryBarHeight}, nullptr);
    // v12: keep the white status strip from being inverted into a black band
    // at display time (Home/Settings don't hit this path). Disable the header
    // polarity compensation for this untitled status strip.
    chrome::recordPaintedHeader(0, false);
    backui::publish(false, pixelui::geometry(screen.device()).back);

    const auto device = screen.device();
    const auto safe = device.safeRect();
    const int buttonSize = chrome::lightHeader ? 44 : 48;
    constexpr int edge = 12;
    const int buttonGap = 24;
    const auto back = pixelui::geometry(device).back;
    const int actionY = back.y + (back.height - buttonSize) / 2;
    const auto white = fui::Paint::solid(fui::Color::White);

    const auto viewBox = fui::makeRect(safe.right() - edge - buttonSize, actionY, buttonSize, buttonSize);
    for (int n = 0; n < 3; ++n)
      screen.target().fill(fui::makeRect(viewBox.x + 12, viewBox.y + 13 + n * 9, 24, 4), white);
    screen.frame().hit(viewBox, ACTION_VIEW, 0, fui::InputTouch);

    fui::ButtonProps button;
    button.styles = fui::plainStyles(fui::Paint::solid(fui::Color::White));
    button.borderEdges = fui::EdgesNone;
    button.minTouchSize = buttonSize;
    const int shift = buttonSize + buttonGap;
    button.icon = fui::bitmapFromIcon(icon_search_32);
    button.action = ACTION_SEARCH;
    screen.button(button,
                  fui::makeRect(safe.right() - edge - buttonSize - shift, actionY, buttonSize, buttonSize));
    if (device.hasTouch) {
      button.icon = fui::bitmapFromIcon(icon_refresh_cw_32);
      button.action = ACTION_REBUILD;
      screen.button(button, fui::makeRect(safe.right() - edge - 2 * buttonSize - buttonGap - shift, actionY,
                                          buttonSize, buttonSize));
    }
    return;
  }

  pixelui::copyNatural(pixelTitle, sizeof(pixelTitle), headerTitle());
  libraryui::header(screen, pixelHeader, pixelTitle, libraryReady() && !degraded && view == View::Books,
                    fui::bitmapFromIcon(icon_search_32), fui::bitmapFromIcon(icon_refresh_cw_32), ACTION_SEARCH,
                    ACTION_REBUILD, libraryReady() && view == View::Books && isRecentSort(sortOrder) ? ACTION_VIEW : 0,
                    gridView(), 0);
}

bool LibraryListActivity::homeSlotInfo(int slot, std::string& path, std::string& title) {
  path.clear();
  title.clear();
  if (slot < 0 || slot >= kHomeSlots) return false;

  if (index.isOpen()) {
    const int total = index.bookCount();
    if (slot < total) {
      const uint16_t ordinal = index.ordinalForRow(library::SortOrder::DateAddedDesc, static_cast<uint16_t>(slot));
      library::ClixRecord record{};
      if (ordinal != 0xffff && index.readRecord(ordinal, record) && index.readPath(record, path)) {
        index.readTitle(record, title);
        if (title.empty()) {
          const auto slash = path.find_last_of("/\\");
          title = slash == std::string::npos ? path : path.substr(slash + 1);
        }
        return true;
      }
    }
  }

  const auto& books = RECENT_BOOKS.getBooks();
  if (slot < static_cast<int>(books.size())) {
    path = books[static_cast<size_t>(slot)].path;
    title = books[static_cast<size_t>(slot)].title;
    if (title.empty()) title = path;
    return !path.empty();
  }
  path.clear();
  title.clear();
  return false;
}

int LibraryListActivity::countFacet(library::Facet facet) {
  if (!index.isOpen()) return 0;
  const int total = index.bookCount();
  if (total <= 0) return 0;
  const auto order = library::facetOrder(facet);
  std::string value;
  std::string folded;
  std::string previous;
  value.reserve(160);
  folded.reserve(160);
  previous.reserve(160);
  int count = 0;
  bool first = true;
  for (int row = 0; row < total; ++row) {
    if ((row & 63) == 0) delay(1);
    const uint16_t ordinal = index.ordinalForRow(order, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xffff || !index.readRecord(ordinal, record) || !library::readFacet(index, record, facet, value))
      continue;
    library::foldInto(value, folded);
    if (first || folded != previous) {
      ++count;
      previous = folded;
      first = false;
    }
  }
  return count;
}

bool LibraryListActivity::openHomeSlot(int slot) {
  std::string path;
  std::string title;
  if (!homeSlotInfo(slot, path, title) || path.empty()) return false;
  RenderLock lock;
  app.clearTapFlash();
  closeIndex();
  onSelectBook(path);
  return true;
}

void LibraryListActivity::homeCardAction(int value) {
  app.clearTapFlash();
  if (value >= 0 && value < kHomeSlots) {
    openHomeSlot(value);
    return;
  }
  if (value == 8) {
    RenderLock lock(*this);
    closeRouting();
    facetChoices.deactivate();
    facetFilter = {};
    query.clear();
    headerSearchTitle.clear();
    groupsCollapsed = false;
    activeTabIndex = 0;
    sortOrder = library::SortOrder::DateAddedDesc;
    view = View::Books;
    applyFilter();
    activeNav().reset();
    resetUi();
    requestUpdate();
    return;
  }
  if (value == 9) {
    if (index.isOpen()) openFacetPicker(library::Facet::Author);
    return;
  }
  if (value == 10) {
    if (index.isOpen()) openFacetPicker(library::Facet::Series);
    return;
  }
  if (value == 11) {
    showPreferences();
    return;
  }
}

void LibraryListActivity::buildHome(UiScreen& screen) {
  const auto ink = fui::Paint::solid(fui::Color::Black);
  const auto paper = fui::Paint::solid(fui::Color::White);

  // Keep the landing view strictly paint-only. Counting facets walks the whole
  // index and sdFreeBytes() walks the FAT; both were measured as entry stalls.
  // Book count is O(1) from the index header; the remaining cards are links.
  homeCatalogCount = index.isOpen() ? static_cast<uint16_t>(std::min<int>(index.bookCount(), 0xffff)) : 0;
  homeAuthorCount = 0;
  homeSeriesCount = 0;
  homeCardFree = 0;
  homeCardTotal = 0;

  const auto body = screen.body();
  const int gap = 6;
  const int coverHeight = screen.device().height > screen.device().width ? 146 : 118;
  const int cellWidth = std::max(48, (body.width - gap * (kHomeCoversPerRow - 1)) / kHomeCoversPerRow);

  fui::TextStyle section;
  section.font = 4;
  section.maxLines = 1;
  section.bold = true;

  const auto drawCover = [&](fui::Rect cell, int slot) {
    screen.target().stroke(cell, ink, pixelui::kBorder);
    std::string path;
    std::string title;
    homeSlotInfo(slot, path, title);

    // No synchronous SD/BMP work on the landing frame. Covers are painted by
    // the existing grid view; this fast overview uses a placeholder + title.
    (void)path;
    const auto art = cell.inset(fui::Insets{pixelui::kBorder, pixelui::kBorder, pixelui::kBorder, 28});
    GUI.drawCoverPlaceholder(renderer, Rect{art.x, art.y, art.width, art.height});

    const auto strip = fui::makeRect(cell.x + pixelui::kBorder, cell.bottom() - 27, cell.width - 2 * pixelui::kBorder,
                                     25);
    screen.target().fill(strip, paper);
    pixelui::copyCaps(pixelTitle, sizeof(pixelTitle), title.empty() ? "—" : title.c_str());
    fui::TextStyle caption;
    caption.font = pixelui::kSmall;
    caption.maxLines = 1;
    caption.align = fui::TextAlign::Center;
    pixelui::fitLabel(screen.target(), pixelTitle, strip.width - 6, caption);
    screen.target().text(strip, pixelTitle, caption);
    screen.frame().hit(cell, ACTION_HOME_CARD, slot, fui::InputTouch);
  };

  const auto titleBand = screen.takeTop(30, 2);
  screen.target().text(titleBand, tr(STR_LIBRARY_HOME_DISCOVER), section);
  const auto discoverRow = screen.takeTop(coverHeight, 8);
  for (int n = 0; n < kHomeCoversPerRow; ++n) {
    const auto cell = fui::makeRect(discoverRow.x + n * (cellWidth + gap), discoverRow.y, cellWidth, discoverRow.height);
    drawCover(cell, n);
  }

  const auto recentTitle = screen.takeTop(30, 8);
  screen.target().text(recentTitle, tr(STR_LIBRARY_HOME_RECENT_ADDED), section);
  const auto recentRow = screen.takeTop(coverHeight, 8);
  for (int n = 0; n < kHomeCoversPerRow; ++n) {
    const auto cell = fui::makeRect(recentRow.x + n * (cellWidth + gap), recentRow.y, cellWidth, recentRow.height);
    drawCover(cell, kHomeCoversPerRow + n);
  }

  const auto browseTitle = screen.takeTop(28, 10);
  screen.target().text(browseTitle, tr(STR_LIBRARY_HOME_BROWSE), section);

  char catalogValue[64], authorValue[64], seriesValue[64], storageValue[64];
  std::snprintf(catalogValue, sizeof(catalogValue), tr(STR_LIBRARY_HOME_BOOKS), unsigned(homeCatalogCount));
  std::snprintf(authorValue, sizeof(authorValue), tr(STR_LIBRARY_HOME_ITEMS), unsigned(homeAuthorCount));
  std::snprintf(seriesValue, sizeof(seriesValue), tr(STR_LIBRARY_HOME_ITEMS), unsigned(homeSeriesCount));
  std::snprintf(storageValue, sizeof(storageValue), tr(STR_LIBRARY_HOME_FREE),
                static_cast<unsigned>(homeCardFree / (1024ULL * 1024ULL)));

  const char* labels[4] = {tr(STR_LIBRARY_HOME_CATALOG), tr(STR_LIBRARY_HOME_AUTHORS), tr(STR_LIBRARY_HOME_SERIES),
                           tr(STR_LIBRARY_HOME_ON_CARD)};
  const char* values[4] = {catalogValue, authorValue, seriesValue, storageValue};
  const auto drawStat = [&](fui::Rect cell, int index) {
    screen.target().stroke(cell, ink, pixelui::kBorder);
    fui::TextStyle labelStyle;
    labelStyle.font = 4;
    labelStyle.maxLines = 1;
    labelStyle.bold = true;
    screen.target().text(cell.inset(fui::Insets{8, 4, 8, 26}), labels[index], labelStyle);
    fui::TextStyle valueStyle;
    valueStyle.font = 3;
    valueStyle.maxLines = 1;
    screen.target().text(cell.inset(fui::Insets{8, 28, 8, 4}), values[index], valueStyle);
    screen.frame().hit(cell, ACTION_HOME_CARD, 8 + index, fui::InputTouch);
  };
  const int statWidth = (body.width - gap) / 2;
  for (int row = 0; row < 2; ++row) {
    const auto band = screen.takeTop(52, 6);
    if (band.height <= 0) break;
    drawStat(fui::makeRect(band.x, band.y, statWidth, band.height), row * 2);
    drawStat(fui::makeRect(band.x + statWidth + gap, band.y, band.width - statWidth - gap, band.height), row * 2 + 1);
  }
}

void LibraryListActivity::buildScreen(UiScreen& screen) {
  if (!libraryReady()) {
    pixelui::FontScope fonts(uiTarget, renderer, I18N.getLanguage() != Language::EN);
    buildHeader(screen);
    const auto& metrics = UITheme::getInstance().getMetrics();
    const bool covers = gridView();
    pixelui::begin(screen, (covers ? 0 : libraryui::kFooterHeight) +
                               (mappedInput.hasTouch() ? 0 : metrics.buttonHintsHeight) + navBottomReserve());
    // v33: the finished cover grid opens straight onto the shelf without the
    // legacy Recent/Collections/Filter tab band. The loading shell must match
    // that geometry instead of briefly showing the old tab row and then
    // removing it when the index becomes ready.
    if (!covers) libraryui::filterTabs(screen, activeTabIndex, fui::NO_ACTION);
    const auto area = libraryui::entryBackdrop(renderer, screen.target(), screen.device(), screen.body(), covers,
                                               entryBookCount(), selectedEntry());
    if (covers) libraryui::loadingNotice(screen.target(), area, tr(STR_LIBRARY_LOADING));
    return;
  }
  if (view == View::Settings) {
    buildPreferences(screen);
    return;
  }
  if (view == View::Home) {
    const auto& metrics = UITheme::getInstance().getMetrics();
    pixelui::FontScope fonts(uiTarget, renderer, I18N.getLanguage() != Language::EN);
    buildHeader(screen);
    pixelui::begin(screen, mappedInput.hasTouch() ? 0 : metrics.buttonHintsHeight);
    buildHome(screen);
    return;
  }
  const auto& metrics = UITheme::getInstance().getMetrics();
  const char* title = headerTitle();
  bool unicode = I18N.getLanguage() != Language::EN;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(title); p && *p; ++p) unicode |= *p >= 0x80;
  pixelui::FontScope fonts(uiTarget, renderer, unicode);
  buildHeader(screen);
  pixelui::begin(screen, (gridView() ? 0 : libraryui::kFooterHeight) +
                             (mappedInput.hasTouch() ? 0 : metrics.buttonHintsHeight) + navBottomReserve());

  if (view == View::Books && gridView()) {
    // v16: the sort pill and the rule under it are gone. The grid starts at the
    // top of the body, which lifts every cover by the old 50px + 4px bar; the
    // page dots below continue to provide the only chrome in this view.
    // Sort order is fixed to "date added" (see onEnter / applyFilter), so no
    // sort hit rectangles are registered here either.
  } else {
    libraryui::filterTabs(screen, activeTabIndex, ACTION_TAB, ACTION_VIEW,
                          activeTabIndex == 0 ? isDescending(sortOrder) : bool(descendingTabs & 2));
  }
  if (view == View::Categories || view == View::Facets) {
    buildFilterRows(screen);
    return;
  }
  if (facetFilter.active()) {
    fui::TextStyle status;
    status.font = 3;
    status.maxLines = 1;
    const auto& chosen = facetFilter.forFacet(facetKind);
    screen.target().text(screen.takeTop(libraryui::kFilterCaptionHeight, libraryui::kFilterCaptionGap),
                         chosen.value.empty() ? tr(STR_LIBRARY_FILTERED) : chosen.value.c_str(), status);
  }
  if (bookRowCount() == 0) {
    const char* message = tr(STR_LIBRARY_NO_RESULTS);
    if (filterFailed) {
      message = tr(STR_LIBRARY_FILTER_UNAVAILABLE);
    } else if (!resultMapped()) {
      message = isRecentSort(sortOrder) ? tr(STR_LIBRARY_NO_RECENT) : tr(STR_LIBRARY_EMPTY);
    }
    screen.centeredText(message);
    if (!gridView()) {
      char count[48];
      std::snprintf(count, sizeof(count), tr(STR_COVER_BOOK_COUNT), 0U);
      libraryui::countFooter(screen, count);
    }
    return;
  }
  if (gridView())
    buildGrid(screen);
  else {
    buildRows(screen);
    if (!gridView()) {
      char count[48];
      std::snprintf(count, sizeof(count), tr(STR_COVER_BOOK_COUNT), unsigned(bookRowCount()));
      libraryui::countFooter(screen, count);
    }
  }
}

const char* LibraryListActivity::headerTitle() const {
  if (view == View::Settings) return tr(STR_LIBRARY_SETTINGS);
  if (view == View::Home) return tr(STR_LIBRARY);
  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();
  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);
}

void LibraryListActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch() || groupsCollapsed || view != View::Books) return;
  const char* help = nullptr;
  if (!tabsFocused() && isRecentSort(sortOrder) && listCount() > 0)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);  // recent rows: hold opens the row menu
  else if (!tabsFocused() && deleteEligible() && listCount() > 0)
    help = tr(STR_HOLD_OPEN_TO_DELETE);
  else if (!tabsFocused() && groupable())
    help = tr(STR_LIBRARY_HOLD_GROUPS);
  if (!help) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const int y = renderer.getScreenHeight() - metrics.buttonHintsHeight - lineHeight;
  GUI.drawHelpText(renderer, Rect{SIDE_PADDING, y, renderer.getScreenWidth() / 2 - SIDE_PADDING, lineHeight}, help);
}

// OptionPopup is a self-contained modal: it owns the whole frame (hints
// included) whenever it is up, mirroring the FileBrowser pattern.
void LibraryListActivity::render(RenderLock&& lock) {
  homecover::cancelScenePack();
  preparedCover.cancel();
  coverPrefetch.cancelLoad();
  if (optionPopup.processRender(renderer, mappedInput)) return;
  if (coverWorkRequested.exchange(false) && !presentationPending && coverWorkPaint == paintclock::counter() &&
      gridOrientation == static_cast<uint8_t>(renderer.getOrientation()) &&
      gridInverted == (SETTINGS.screenInverted != 0)) {
    if (loadPendingCover()) return;
  }
  presentationPending = false;
  UiTabListActivity::render(std::move(lock));
  if (!libraryReady()) {
    if (entryPhase == EntryPhase::Shell) LOG_DBG("LIB", "entry first frame=%lu ms", millis() - entryStartedAt);
    entryPhase = EntryPhase::Preparing;
    activityManager.requestIdleWork(*this);
  } else if (coverPresentation == CoverPresentation::Notice) {
    // The loading window has reached the panel before any cover file is opened.
    coverPresentation = CoverPresentation::Loading;
    requestUpdate(true);
  }
}

bool LibraryListActivity::presentationComplete() const {
  if (view == View::Home) return libraryReady();
  return libraryReady() && (!gridView() || bookRowCount() == 0 || coverPresentation == CoverPresentation::Complete);
}

void LibraryListActivity::runIdleWork() {
  if (!libraryReady()) {
    if (entryPhase == EntryPhase::Preparing && activityManager.idleWorkIsCurrent(*this)) initializeLibrary();
    return;
  }
  if (!prefetchCancelled && !presentationPending && !optionPopup.isActive() &&
      activityManager.idleWorkIsCurrent(*this) && prefetchWorkPaint == paintclock::counter() &&
      gridOrientation == static_cast<uint8_t>(renderer.getOrientation()) &&
      gridInverted == (SETTINGS.screenInverted != 0) && gridLibraryRevision == library::libraryContentRevision() &&
      gridSceneRevision == homecover::sceneRevision()) {
    if (preparedCover.writing())
      preparedCover.step();
    else if (nativeMissing)
      prepareVisibleCover();
    else if (homecover::scenePackPending())
      homecover::stepScenePack();
    else
      prefetchNextCover();
  } else {
    coverPrefetch.cancelLoad();
    preparedCover.cancel();
    homecover::cancelScenePack();
  }
}

// Only the NeuInk cover grid is a top-level page; Settings/Categories/Facets
// are sub-pages where the shared bar gives way to the full list.
int LibraryListActivity::navTabIndex() const {
  return view == View::Books ? navbar::TabLibrary : -1;
}
// Bottom reserve for the shared bar, folded into every pixelui::begin().
int LibraryListActivity::navBottomReserve() const {
  return navTabIndex() >= 0 ? navbar::bottomReserve() : 0;
}

void LibraryListActivity::drawFooter() {
  if (!libraryReady()) return;
  if (view != View::Books) {
    UiListActivity::drawFooter();
    return;
  }
  drawHoldHelp();

  const bool backGoesHome = tabsFocused() && !groupsCollapsed && !filtering();
  const char* backLabel = backGoesHome ? tr(STR_HOME) : tr(STR_BACK);
  const char* confirmLabel = groupsCollapsed ? tr(STR_SELECT) : tr(STR_OPEN);
  const bool canSearch = tabsFocused() && !degraded;
  const auto labels = mappedInput.mapLabels(backLabel, tabsFocused() ? tr(STR_TOGGLE) : confirmLabel,
                                            canSearch ? tr(STR_SEARCH) : tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
