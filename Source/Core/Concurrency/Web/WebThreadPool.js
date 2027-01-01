/**
 * @file WebThreadPool.js
 * @brief pthread 를 돌릴 브라우저 워커 풀(Emscripten JS 라이브러리) — C++ 쪽은 Core/Concurrency/thread.cpp.
 * @details 풀(`-sPTHREAD_POOL_SIZE`)이 비면 `pthread_create` 는 워커를 새로 만들고 돌아오는데, 그 워커는 메인 스레드가 이벤트 루프로 돌아가야 뜬다. 메인이 그 스레드를 기다리면
 *          시한까지 멈춘다. 그래서 만들기 전에 빈 워커 하나를 다 실을 때까지 JSPI 로 기다린다.
 *          https://emscripten.org/docs/porting/pthreads.html ("Blocking on the main browser thread", PTHREAD_POOL_SIZE)
 */
addToLibrary({
    swWebThreadPoolHasIdleWorker__deps: ['$PThread'],
    swWebThreadPoolHasIdleWorker: () => (PThread.unusedWorkers.length > 0 ? 1 : 0),

    swWebThreadPoolAddWorker__deps: ['$PThread'],
    swWebThreadPoolAddWorker__async: 'auto',
    swWebThreadPoolAddWorker: () => PThread.loadWasmModuleToWorker(PThread.allocateUnusedWorker()).then(() => {}),
});
