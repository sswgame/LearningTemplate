/**
 * @file AsyncLogBackend.h
 * @brief 기본 로그 백엔드입니다. 포맷 · 리스너 · 비동기 큐를 맡고, 한 줄은 출력 장치(`ILogOutput`)에 넘깁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/LockedMulticastDelegate.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    class FileLogOutput;
    class ILogOutput;

    // ------------------------------------------------------------------------------
    // 1) AsyncLogBackend — 기본 백엔드. `initialize` 가 장치를 연 뒤 전역 백엔드가 비어 있으면 자신을 등록한다(`Logger::registerGlobalBackend`)
    // ------------------------------------------------------------------------------
    /**
     * @class AsyncLogBackend
     * @brief 기본 로그 백엔드입니다. 포맷 · 리스너 · 비동기 큐를 맡고, 출력은 `ILogOutput` 에 넘깁니다.
     * @details 큐 · 쓰기 스레드는 `Writer`, 출력 장치 목록과 그 잠금은 `OutputSet` 이 들고, 줄 포맷과 리스너는 이 클래스가 맡습니다. 장치마다 자기 락을 가지므로 파일 I/O 가 느려도 콘솔이 멈추지 않습니다. 기본으로 콘솔 · 파일 출력을 하나씩 달고
     *          시작하며, `addOutput` 으로 더 붙일 수 있습니다(에디터 패널 · 네트워크 등. 그때도 이 클래스를 고칠 필요는 없습니다).
     *          매크로가 부르는 전역 진입점(`Logger`)는 아래층(Log)에 있고, 이 백엔드는 파일 · 크래시 · 모듈을 알아야 해서 위층(Log/Backend)에 있습니다.
     */
    class SW_API AsyncLogBackend final : public ILogBackend
    {
    public:
        /** @brief 로그 레코드 · 쓰기 스레드의 할당 태그입니다 — 부른 쪽이 아니라 로거의 몫이다(리스너는 자기 태그를 붙인다). */
        static constexpr MemoryTag kMemoryTag = MemoryTag::EngineMisc;
        /**
         * @brief 기본 출력 장치(콘솔 · 파일)를 하나씩 답니다. 전역 칸 등록은 장치를 연 뒤(`initialize`)에 한다.
         * @param fixedLogFilePath 파일 장치가 쓸 파일 하나(`-log-file`). 비면 `Logs` 에 날짜 · 세션 이름으로 쓴다(`FileLogOutput`).
         */
        explicit AsyncLogBackend( AbsolutePath fixedLogFilePath = {} );
        /** @brief 전역 백엔드가 자신이면 등록을 해제합니다. 출력 장치를 닫는 일은 shutdown 이 합니다. */
        ~AsyncLogBackend() override;

        AsyncLogBackend( const AsyncLogBackend& )            = delete;
        AsyncLogBackend& operator=( const AsyncLogBackend& ) = delete;

        /**
         * @brief 출력 장치를 열고(로그 폴더 생성 포함) 비동기 I/O 작업 스레드를 시작한 뒤, 전역 백엔드가 비어 있으면 자신을 등록합니다.
         * @details 등록 때 백엔드 앞에 쌓인 줄이 넘어오므로 장치가 열린 뒤여야 파일에 남는다.
         */
        void initialize() override;
        /** @brief 큐를 모두 비우고 작업 스레드를 안전하게 끝냅니다. */
        void shutdown() override;

        /** @brief 사건을 포맷해 리스너와 출력 장치에 넘깁니다(큐에 넣거나 바로 쓴다). */
        void writeEvent( const LogEvent& event ) override;
        /** @brief 한 줄이 쓰일 때 호출할 리스너를 붙이고 그 구독을 돌려줍니다. 어느 스레드에서나 부를 수 있습니다(`LockedMulticastDelegate`). */
        Subscription registerLogWrittenListener( const LogWrittenDelegate& listener ) override;

        /** @brief 로그 파일이 있는 폴더의 경로입니다. 파일 출력 장치에 물어 답합니다. */
        string_view getLogFolderPath() const override;
        string      getLogFilePath() const override;
        /**
         * @brief 큐에 남은 줄을 이 스레드에서 모두 쓰고 장치 버퍼를 내보냅니다. 백엔드 락을 바로 잡지 못하면 포기합니다(기다리면 크래시가 멈춤이 된다).
         * @details 크래시 리포트 · "로그 + std::abort" 치명 경로가 부릅니다 — 큐에 넣기만 하고 프로세스가 끝나면 크래시 직전의 경고 · 정보
         *          줄과 파일의 stdio 버퍼가 사라집니다.
         */
        void flushForCrash() override;
        /** @brief `JSONLinesLogOutput` 을 달고 콘솔 장치를 끕니다(두 번째부터는 true 만 돌려줍니다). 장치 상한에 걸리면 false 입니다. */
        bool enableJSONLinesOutput();
        /** @brief 이 백엔드가 든 "한 번만" 알림 상태입니다. */
        LogOnceClaims* findOnceClaims() override { return &_onceClaims; }

    private:
        friend struct AsyncLogBackendTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @class OutputSet
         * @brief 출력 장치 목록과 그 잠금입니다. 장치를 부르는 일(`open` · `close` · `write`)은 모두 `Snapshot` 으로 잠금 밖에서 합니다.
         * @details 잠금은 잎 락입니다 — 락을 쥔 채 로그 · 장치 · 리스너를 부르지 않습니다. 그 호출이 남기는 로그가 이 백엔드로 되돌아와 같은 락을 잡으면
         *          재진입 불가라 같은 스레드가 영구 정지합니다(예: 로그 폴더를 못 만들어 남긴 오류가 `initialize` 를 멈춤). 장치는 `add` 로 붙기만 하고
         *          떼지 않으므로(이 목록이 소유) 복사한 포인터는 백엔드 수명 동안 유효합니다.
         */
        class OutputSet
        {
        public:
            /**
             * @brief 달 수 있는 출력 장치의 최대 개수입니다.
             * @details `Snapshot` 은 포인터를 고정 배열로 복사해 오고 쓰기는 락 밖에서 합니다(느린 파일 I/O 가 콘솔을 막지 않도록). 그 배열의 크기가 곧 이 상한이고,
             *          `add` 도 이 값으로 거절합니다.
             */
            static constexpr uint32 kMaxOutput = 8;

            /** @brief 어느 순간에 달려 있던 장치의 포인터 사본입니다. 잠금 밖에서 장치를 부릅니다. */
            struct Snapshot
            {
                ILogOutput* _arrDevice[kMaxOutput]{};
                uint32      _count{ 0 };

                /** @brief 모두 열고 열지 못한 장치 수를 돌려줍니다(열지 못한 장치는 쓰기를 무시하고 이유를 스스로 남깁니다). */
                [[nodiscard]] uint32 openAll() const;
                /** @brief 모두 닫습니다. */
                void closeAll() const;
                /** @brief 모든 장치에 한 줄을 씁니다. 장치마다 자기 락을 가집니다. */
                void write( const LogRecord& record ) const;
                /** @brief 크래시 경로의 `write` 입니다. 장치 락을 기다리지 않습니다. */
                void writeWithoutWaiting( const LogRecord& record ) const;
                /** @brief 장치마다 쌓인 버퍼를 내보냅니다. 장치 락을 기다리지 않습니다. */
                void flushWithoutWaiting() const;
            };

            OutputSet();

            /**
             * @brief 출력 장치를 하나 더 답니다.
             * @param output 소유권을 가져갑니다. nullptr 이면 무시합니다.
             * @param bOpen 달기 전에 `open` 합니다(이미 초기화된 백엔드).
             * @return 실제로 달았으면 true. 상한(`kMaxOutput`)을 넘으면 false 이고, 그때 `output` 은 그대로 파괴됩니다.
             * @warning 상한을 넘기면 받아서 `open` 해 놓고 디스패치에서 말없이 빠뜨리는 대신, 거절하고 거절했다고 알립니다.
             *          조용히 무시하든 조용히 파괴하든 호출하는 쪽에게는 똑같이 보이지 않는 실패이기 때문입니다.
             */
            bool add( unique_ptr<ILogOutput> output, bool bOpen );
            /** @brief 달려 있는 장치의 사본입니다. */
            [[nodiscard]] Snapshot snapshot();
            /** @brief 크래시 경로의 `snapshot` 입니다. 락을 바로 잡지 못하면 false 입니다. */
            [[nodiscard]] bool trySnapshot( Snapshot& outSnapshot );
            /** @brief `needsStructuredProperties` 장치가 달렸으면 true 입니다(생산자가 줄마다 JSON 을 만들지 정한다). */
            [[nodiscard]] bool needsStructured() const { return _bNeedsStructured.load( std::memory_order_acquire ); }

        private:
            /** @brief `snapshot` 의 몸통입니다. `_mutex` 는 부른 쪽이 쥐었다. */
            [[nodiscard]] Snapshot copyLocked() const SW_REQUIRES_LOCK( _mutex );

        private:
            mutex                                      _mutex; ///< 장치 목록을 보호한다
            vector<unique_ptr<ILogOutput>> _listOutput SW_GUARDED_BY( _mutex );
            atomic<bool>                               _bNeedsStructured;
        };

        /**
         * @class Writer
         * @brief 레코드 큐와 그것을 꺼내 `OutputSet` 의 장치에 쓰는 스레드입니다(잠들기 · 깨우기 포함). 파괴되면 스레드를 세웁니다.
         */
        class Writer
        {
        public:
            explicit Writer( OutputSet& outputSet );
            /** @brief `stop` 입니다. 쓰기 스레드는 실행 깃발만 보므로 스레드 소멸자의 합류보다 먼저 세워야 합니다. */
            ~Writer();

            Writer( const Writer& )            = delete;
            Writer& operator=( const Writer& ) = delete;

            /** @brief 쓰기 스레드를 시작합니다. */
            void start();
            /** @brief 큐를 모두 비우고 쓰기 스레드를 끝냅니다. 시작하지 않았으면 아무것도 하지 않습니다. */
            void stop();
            /** @brief `start` 와 `stop` 사이면 true 입니다. 쓰는 스레드는 락 없이 읽습니다. */
            [[nodiscard]] bool isStarted() const { return _bStarted; }
            /** @brief 레코드를 큐에 넣고 쓰기 스레드를 깨웁니다. 시작 전이거나 큐가 가득 차 있는 동안 스레드가 끝나면 이 스레드에서 바로 씁니다. */
            void submit( LogRecord&& record );
            /** @brief 큐에서 한 줄을 꺼냅니다(크래시 경로). */
            [[nodiscard]] bool tryDequeue( LogRecord& outRecord ) { return _pQueue->dequeue( outRecord ); }

        private:
            static constexpr uint32 kQueueCapacity = 4096; ///< 레코드 큐의 칸 수

            /** @brief 백그라운드 I/O 작업 스레드의 루프입니다. */
            void workerLoop();
            /** @brief 큐에 남은 로그를 모두 비우고 기록합니다. */
            void flushQueue();
            /** @brief 작업 스레드가 잠들었거나 잠들려 하면 깨웁니다(큐에 넣은 뒤 · 큐가 차 자리를 기다릴 때). */
            void wake();

        private:
            OutputSet&                                             _outputSet;
            unique_ptr<ConcurrentQueue<LogRecord, kQueueCapacity>> _pQueue; ///< 힙에 둔다 — 레코드마다 인라인 줄 칸(256 B)이 있어 4096 칸이 1 MB 를 넘는다(백엔드를 스택에 두면 넘친다)
            sw::thread                                             _workerThread;
            condition_variable                                     _cv;
            mutex                                                  _cvMutex; ///< 조건 변수 대기용 뮤텍스
            atomic<bool>                                           _bIsRunning;
            atomic<bool>                                           _bStarted;
            /**
             * @brief 작업 스레드가 조건 변수에서 잠들려 하거나 잠들어 있으면 true 입니다. 생산자는 이때만 깨웁니다.
             * @details 작업 스레드는 `_cvMutex` 를 쥔 채 이 값을 올리고(seq_cst) 큐를 확인한 뒤 잠들고, 생산자는 넣기 → 펜스 → 이 값을 봅니다(Dekker 짝).
             *          생산자는 깨우기 전에 `_cvMutex` 를 한 번 잡았다 놓아, 작업 스레드가 확인과 잠들기 사이에 있을 때 깨우기를 놓치지 않게 합니다.
             */
            atomic<bool> _bWorkerSleeping;
        };

        /**
         * @brief 출력 장치를 하나 더 답니다. 이미 초기화된 뒤라면 바로 `open` 합니다(`OutputSet::add`).
         */
        bool addOutput( unique_ptr<ILogOutput> output );

    private:
        /**
         * @brief 메모리 리스너(에디터 콘솔 UI · 테스트 캡처)입니다. 방송은 잠금 밖에서 불변 사본을 부르고, 해제는 그 전에 시작한 방송이 끝나기를 기다린다
         *        (콘솔 패널 파괴 · 모듈 언로드 뒤에 그 코드로 들어가지 않게). 자기 잎 잠금을 가진다.
         */
        LockedMulticastDelegate<void( const LogEntry& )> _onLogWritten;
        LogOnceClaims                                    _onceClaims; ///< `LogOnce` 의 상태 — 전역 백엔드일 때만 읽힌다
        OutputSet                                        _outputSet;
        FileLogOutput*                                   _pFileOutput;               ///< `_outputSet` 이 소유한다. getLogFolderPath 용 비소유 포인터
        Writer                                           _writer;                    ///< `_outputSet` 뒤에 둔다 — 먼저 파괴돼 스레드가 선 뒤에 장치가 사라진다
        atomic<bool>                                     _bJSONLinesEnabled;         ///< `enableJSONLinesOutput` 이 이미 장치를 달았다
        Logger::GlobalBackendSubscription                _globalBackendSubscription; ///< `initialize` 때 비어 있던 전역 칸에 건 등록(이미 다른 백엔드가 있으면 빈 토큰)
    };
} // namespace sw
