#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
MAIN=(ROOT/'src/main.cpp').read_text(encoding='utf-8')
PDF=(ROOT/'src/pdf_session_runtime.h').read_text(encoding='utf-8')
CMAKE=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)

# Core PDF session state must no longer be exposed as mutable references.
for pattern in (
    r'^\s*bool& DocumentActive\(\)', r'^\s*bool& PageBusy\(\)', r'^\s*bool& SearchBusy\(\)',
    r'^\s*bool& HasText\(\)', r'^\s*std::vector<std::wstring>& TextPages\(\)',
    r'^\s*std::wstring& TextStatusError\(\)', r'^\s*std::uint64_t& Generation\(\)',
    r'^\s*std::uint64_t& PageRequestGeneration\(\)', r'^\s*PdfDocumentDescriptor& Document\(\)',
    r'^\s*std::shared_ptr<PdfDocumentSession>& Session\(\)', r'^\s*std::uint32_t& PageIndex\(\)',
    r'^\s*std::optional<std::uint32_t>& PendingPageIndex\(\)',
    r'^\s*std::optional<PdfPageRequestState>& QueuedPageRequest\(\)',
    r'^\s*std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>>& PageCache\(\)',
    r'^\s*std::unordered_set<std::uint32_t>& PagePrefetchInFlight\(\)',
    r'^\s*std::mutex& PageCacheMutex\(\)', r'^\s*std::shared_ptr<std::atomic<bool>>& PageCancel\(\)',
    r'^\s*std::shared_ptr<std::atomic<bool>>& OpenCancel\(\)', r'^\s*std::shared_ptr<std::atomic<bool>>& TextCancel\(\)'):
    need(re.search(pattern,PDF,re.MULTILINE) is None, f'PDF core state is still exposed mutably: {pattern}')

for token in (
    'BeginDocumentOpen(', 'CompleteDocumentOpen(', 'FailDocumentOpen()', 'ExitDocumentSession()',
    'CommitCachedPage(', 'QueuePageRequest(', 'BeginPageRequest(', 'FinishPageRequest(',
    'StorePageCache(', 'FindPageCache(', 'ReservePagePrefetch(', 'FinishPagePrefetch(',
    'BeginTextExtraction()', 'CancelTextSearch()', 'CompleteTextExtraction('):
    need(token in PDF, f'PDF behavior API missing: {token}')

# ViewerApp must route the core behaviors through the session owner.
for token in (
    'pdfRuntime_.BeginDocumentOpen(', 'pdfRuntime_.CompleteDocumentOpen(', 'pdfRuntime_.ExitDocumentSession()',
    'pdfRuntime_.QueuePageRequest(', 'pdfRuntime_.BeginPageRequest(', 'pdfRuntime_.FinishPageRequest(',
    'pdfRuntime_.ReservePagePrefetch(', 'pdfRuntime_.FinishPagePrefetch(',
    'pdfRuntime_.BeginTextExtraction()', 'pdfRuntime_.CompleteTextExtraction('):
    need(token in MAIN, f'ViewerApp is not routed through PDF behavior API: {token}')

# Old raw cache/prefetch internals must not leak back into main.cpp.
for token in ('PageCache()', 'PagePrefetchInFlight()', 'PageCacheMutex()'):
    need('pdfRuntime_.'+token not in MAIN, f'ViewerApp still reaches PDF cache internals: {token}')

# Core read APIs must not be assigned/reset/cleared directly from ViewerApp.
for field in ('DocumentActive','PageBusy','SearchBusy','HasText','TextPages','TextStatusError','Generation',
              'PageRequestGeneration','Session','PageIndex','PendingPageIndex','QueuedPageRequest','DisplayedPreviewEdge'):
    need(re.search(r'pdfRuntime_\.'+field+r'\(\)\s*(?:=|\+\+|--|\+=|-=|\.clear\(|\.reset\(|\.assign\()',MAIN) is None,
         f'ViewerApp still mutates PDF core state directly: {field}')

# The cache-demand and queued-navigation protections that motivated the behavior move remain present.
need('std::max(cached->second->width,cached->second->height)>=previewEdge' in PDF,
     'PDF prefetch demand check was lost')
need('queuedPageRequest_=request; pendingPageIndex_=request.pageIndex; CancelToken(pageCancel_);' in PDF,
     'queued PDF navigation no longer cancels the superseded page render')
need('pagePrefetchInFlight_.count(pageIndex)!=0u' in PDF,
     'PDF speculative prefetch no longer deduplicates in-flight pages')

need('QiewerModularizationV3Phase12PdfBehaviorContract' in CMAKE,'Phase12 contract not registered')
if fail:
    print('MODULARIZATION V3 PHASE12 PDF BEHAVIOR CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: PDF document/page/cache/prefetch/text behavior is owned by PdfSessionRuntime')
