from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main = (root / 'src/main.cpp').read_text(encoding='utf-8')
header = (root / 'src/recipe_save_runtime.h').read_text(encoding='utf-8')
cmake = (root / 'CMakeLists.txt').read_text(encoding='utf-8')
errors = []

required = [
    'unsigned int PendingCount() const noexcept',
    'bool HasQueuedSource(',
    'bool IsRevisionQueued(',
    'RecipeSaveSubmissionAuthority BeginSubmission(',
    'void EnqueueLatest(',
    'WaitTakeNext()',
    'void StartWorker(',
    'bool WorkerJoinable() const noexcept',
    'WorkerNativeHandle()',
    'void RequestWorkerStop()',
    'CancelGenerationsAndDropQueued()',
    'void AccountUndeliveredCompletion()',
    'RecipeSaveCompletionAccounting AccountCompletion(',
    'bool HasFailedSaves() const noexcept',
    'void StoreFailedSave(',
    'FailedSaveSnapshots() const',
]
for token in required:
    if token not in header:
        errors.append(f'RecipeSaveRuntime missing behavior API: {token}')

forbidden_header = [
    r'std::atomic<std::uint64_t>\s*&\s*Generation\s*\(',
    r'GenerationTokens\s*\(\)\s*noexcept\s*\{',
    r'std::atomic<unsigned int>\s*&\s*PendingCount\s*\(',
    r'QueuedRevisions\s*\(\)\s*noexcept\s*\{',
    r'LatestGenerationBySource\s*\(\)\s*noexcept\s*\{',
    r'FailedSaves\s*\(\)\s*noexcept\s*\{',
    r'std::deque<std::unique_ptr<RecipeSaveAsyncResult>>\s*&\s*Queue\s*\(',
    r'std::mutex\s*&\s*QueueMutex\s*\(',
    r'std::condition_variable\s*&\s*QueueCondition\s*\(',
    r'std::thread\s*&\s*Worker\s*\(',
    r'bool\s*&\s*StopWorker\s*\(',
]
for pattern in forbidden_header:
    if re.search(pattern, header):
        errors.append(f'RecipeSaveRuntime still exposes mutable internals: {pattern}')

forbidden_main = [
    'recipeSave_.Generation()',
    'recipeSave_.GenerationTokens()',
    'recipeSave_.QueuedRevisions()',
    'recipeSave_.LatestGenerationBySource()',
    'recipeSave_.FailedSaves()',
    'recipeSave_.Queue()',
    'recipeSave_.QueueMutex()',
    'recipeSave_.QueueCondition()',
    'recipeSave_.Worker()',
    'recipeSave_.StopWorker()',
]
for token in forbidden_main:
    if token in main:
        errors.append(f'ViewerApp still penetrates RecipeSave internals: {token}')

for token in [
    'recipeSave_.BeginSubmission(',
    'recipeSave_.EnqueueLatest(',
    'recipeSave_.WaitTakeNext()',
    'recipeSave_.AccountCompletion(',
    'recipeSave_.CancelGenerationsAndDropQueued()',
    'recipeSave_.StoreFailedSave(',
    'recipeSave_.FailedSaveSnapshots()',
]:
    if token not in main:
        errors.append(f'ViewerApp is not routed through RecipeSave behavior: {token}')

# Shutdown queue cancellation must account for dropped tasks instead of leaving
# a phantom pending-save count after the queue is cleared.
if 'pendingCount_.fetch_sub(static_cast<unsigned int>(dropped)' not in header:
    errors.append('dropped recipe-save queue entries are not removed from pending accounting')

if 'QiewerModularizationV3Phase18RecipeSaveBehaviorContract' not in cmake:
    errors.append('Phase 18 RecipeSave behavior contract is not registered in CMake')
if 'QiewerRecipeSaveRuntimeTests' not in cmake:
    errors.append('RecipeSaveRuntime C++ state-machine test is not registered for Windows builds')

if errors:
    print('PHASE 18 RECIPE SAVE BEHAVIOR CONTRACT FAILED')
    for error in errors:
        print(f'- {error}')
    sys.exit(1)
print('PASS: RecipeSave generations/queue/pending/failures/worker lifecycle are behavior-owned')
