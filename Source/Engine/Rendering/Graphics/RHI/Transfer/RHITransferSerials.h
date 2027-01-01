/**
 * @file RHITransferSerials.h
 * @brief 전송 티켓의 시리얼 발급, 완료 워터마크, 티켓 판정, 읽기 결과 보관을 다섯 백엔드가 같이 씁니다.
 * @details 백엔드마다 다른 것은 "GPU 가 끝냈는지 어떻게 아는가"(DX11 이벤트 쿼리, GL 펜스, DX12 프레임 펜스, Vulkan 전송 작업 펜스)뿐이고, 시리얼을 매기는 규칙과
 *          `Ready` 의 뜻(연속으로 끝난 시리얼의 끝 이하)은 여기 한 곳이 정한다. 그래서 백엔드가 서로 다른 완료 의미를 갖는 일이 생기지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/deque.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferTicket.h"

namespace sw
{
    enum class RHIStagingAllocateResult : uint8;

    /**
     * @struct RHITextureTransferSerials
     * @brief 텍스처 하나에 낸 전송의 시리얼입니다 — 쓰기 전송(업로드)의 첫 · 마지막 시리얼과 마지막 되읽기 시리얼. 다섯 백엔드의 텍스처 기록이 하나씩 든다.
     * @details 첫 시리얼은 bindless 등록 관문(`RHITransferSerials::isFirstUploadComplete`)이, 마지막 시리얼(`getLastSerial`)은 전송 중 파괴 미루기(전송 계약 6)가 본다.
     *          등록은 첫 업로드가 끝나야 받는다 — 주인이 업로드 결과(성공 · 실패)를 확인하기 전에 텍스처를 내보내지 않게 하는 관문이다. 그 뒤의 구간 갱신
     *          (글리프 아틀라스, CPU 텍스처의 구간 쓰기)은 뒤에 낸 프레임보다 먼저 실행되므로(전송 계약 3(b)) 이미 내보낸 텍스처를 다른 쪽(에디터 UI)이 등록하는 것을
     *          막지 않는다. 마지막 전송으로 막으면 구간을 다시 쓰는 텍스처는 등록 시점에 따라 거절됐다(백엔드마다 규칙도 달랐다 — Vulkan 만 "이미 등록됨" 으로 풀었다).
     */
    struct RHITextureTransferSerials
    {
        atomic<uint64> _firstSerial{ 0 };
        atomic<uint64> _lastSerial{ 0 };
        atomic<uint64> _lastReadbackSerial{ 0 }; ///< 마지막으로 읽은 전송(되읽기)의 시리얼 — bindless 등록은 보지 않고, 파괴가 그 복사가 끝날 때까지 자원을 남길 때 쓴다(전송 계약 6, DX12 · Vulkan)

        RHITextureTransferSerials() = default;
        /** @brief 값 사본입니다 — 텍스처 기록이 표에서 빠져 해제 큐로 넘어갈 때 그 순간의 두 시리얼을 담는다(사본은 더 이상 `recordWrite` 를 받지 않는다). */
        RHITextureTransferSerials( const RHITextureTransferSerials& other )
            : _firstSerial{ other._firstSerial.load( std::memory_order_relaxed ) }
            , _lastSerial{ other._lastSerial.load( std::memory_order_relaxed ) }
            , _lastReadbackSerial{ other._lastReadbackSerial.load( std::memory_order_relaxed ) }
        {
        }
        RHITextureTransferSerials& operator=( const RHITextureTransferSerials& other )
        {
            _firstSerial.store( other._firstSerial.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            _lastSerial.store( other._lastSerial.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            _lastReadbackSerial.store( other._lastReadbackSerial.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            return *this;
        }

        /** @brief 쓰기 전송 하나를 적습니다. 첫 시리얼은 처음 한 번만, 마지막 시리얼은 더 큰 값만 받는다(여러 스레드가 제출해 늦게 적은 작은 시리얼이 덮지 않게). */
        void recordWrite( uint64 serial )
        {
            uint64 expectedFirst = 0;
            (void)_firstSerial.compare_exchange_strong( expectedFirst, serial );
            storeLarger( _lastSerial, serial );
        }
        /** @brief 이 텍스처를 읽는 전송(되읽기) 하나를 적습니다. 쓰기로 적으면 올린 적 없는 렌더 타깃이 되읽는 동안 "첫 업로드 전" 으로 보인다. */
        void recordReadback( uint64 serial ) { storeLarger( _lastReadbackSerial, serial ); }
        /** @brief 쓰기 · 되읽기를 통틀어 마지막 전송의 시리얼입니다. 전송한 적이 없으면 0 입니다. */
        [[nodiscard]] uint64 getLastSerial() const
        {
            const uint64 write    = _lastSerial.load();
            const uint64 readback = _lastReadbackSerial.load();
            return write > readback ? write : readback;
        }

    private:
        static void storeLarger( atomic<uint64>& inoutSerial, uint64 serial )
        {
            uint64 last = inoutSerial.load();
            while ( serial > last && inoutSerial.compare_exchange_weak( last, serial ) == false )
            {
            }
        }
    };

    /**
     * @class RHITransferSerials
     * @brief 한 장치의 전송 시리얼을 발급하고 완료 워터마크를 쥡니다.
     * @details 시리얼은 큐 제출 순서대로 매겨야 한다. 그래서 `issue` 는 백엔드가 자기 큐 제출 락을 쥔 채, 제출을 낸 직후에 부른다(같은 락 안). 락 밖에서 발급하면 두
     *          스레드의 시리얼 순서가 큐 실행 순서와 어긋나고, 워터마크가 아직 끝나지 않은 제출을 덮는다.
     *          워터마크는 연속으로 끝난 시리얼의 끝이다. `advanceWatermark( n )` 은 1 ~ n 이 모두 끝났을 때만 부른다.
     */
    class SW_API RHITransferSerials
    {
    public:
        /** @brief @p deviceGeneration 은 이 장치의 세대입니다(`RHIBackendRegistrySubsystem::createDevice` 가 붙인다, 0 이 아니다). */
        explicit RHITransferSerials( uint32 deviceGeneration );

        RHITransferSerials( const RHITransferSerials& )            = delete;
        RHITransferSerials& operator=( const RHITransferSerials& ) = delete;

        /** @brief 이 장치가 발급하는 티켓에 싣는 세대입니다. */
        [[nodiscard]] uint32 getGeneration() const { return _generation; }

        /** @brief 다음 시리얼을 발급합니다. 백엔드의 큐 제출 락 안에서, 제출을 낸 직후에 부릅니다. */
        [[nodiscard]] uint64 issue();

        /** @brief 발급한 시리얼과 세대로 `Accepted` 결과를 만듭니다. */
        [[nodiscard]] RHITransferSubmit makeAccepted( uint64 serial ) const { return RHITransferSubmit::makeAccepted( serial, _generation ); }

        /** @brief 1 ~ @p serial 이 모두 끝났음을 알립니다. 워터마크는 올라가기만 하고, 장치를 잃은 뒤에는 그대로입니다(끝나지 않은 티켓이 `Ready` 가 되지 않게). */
        void advanceWatermark( uint64 serial );

        /** @brief 연속으로 끝난 시리얼의 끝입니다. 어느 스레드에서나 읽습니다. */
        [[nodiscard]] uint64 getWatermark() const { return _watermark.load( std::memory_order_acquire ); }

        /** @brief 시리얼이 워터마크 이하이면 true 입니다. */
        [[nodiscard]] bool isComplete( uint64 serial ) const { return serial != 0 && serial <= getWatermark(); }

        /**
         * @brief 장치 손실을 알립니다. 이후 끝나지 않은 티켓은 `Failed` 입니다. 이미 `Ready` 인 티켓은 그대로 `Ready` 입니다.
         * @details 장치를 잃었다는 사실의 저장소는 여기 하나다 — 백엔드는 자기 손실 플래그를 따로 두지 않고(두면 한쪽만 표시해 제출 진입의 `isLost` 가 놓친다) 이 값을 읽는다.
         * @return 이번 호출이 처음 표시했으면 true, 이미 잃은 상태였으면 false 입니다(처음 본 쪽만 로그를 남길 때 씁니다).
         */
        bool markLost();

        /**
         * @brief 장치를 잃었으면 true 입니다. 어느 스레드에서나 읽습니다.
         * @details 제출 함수는 진입에서 이 값을 보고 `Rejected` 를 돌려준다(계약 2). 잃은 뒤에는 펜스가 끝나지 않아 워터마크가 멈추고 스테이징 링이 비지 않으므로,
         *          `Busy` 를 돌려주면 호출자(`submitWhileBusy`, 다음 프레임의 재제출)가 끝없이 다시 낸다.
         */
        [[nodiscard]] bool isLost() const { return _bLost.load( std::memory_order_acquire ) == SW_TRUE; }

        /**
         * @brief 스테이징 링의 할당 결과를 제출 결과로 옮깁니다. 링을 쓰는 백엔드는 모두 이 한 곳으로 옮깁니다.
         * @details `Allocated` → `Accepted`, `Full` → `Busy`, `TooLarge` → `Rejected` 이고, 장치를 잃었으면 무엇이든 `Rejected` 입니다 — `Busy` 는 GPU 가 진행하면
         *          비는 경우에만 쓰는데 잃은 장치는 진행하지 않는다. `Allocated` 인데 `Rejected` 를 받았으면 호출자가 구간을 `RHIStagingAllocator::free` 로 놓습니다.
         */
        [[nodiscard]] RHISubmitResult classifyStagingAllocation( RHIStagingAllocateResult result ) const;

        /**
         * @brief 티켓을 판정합니다. 무효 티켓, 다른 세대의 티켓, 발급한 적 없는 시리얼은 오류를 남기고 `Failed` 입니다.
         * @details 워터마크 이하면 `Ready`, 장치를 잃었으면 `Failed`, 아니면 `Pending` 입니다. 백엔드는 이 값이 `Pending` 일 때만 자기 완료 확인을 진행합니다.
         */
        [[nodiscard]] AsyncLoadState classify( RHITransferTicket ticket ) const;

        /**
         * @brief 첫 쓰기 전송(업로드)이 끝났는지 봅니다. 전송한 적이 없으면 true 입니다(렌더 타깃 · 내용을 아직 올리지 않은 텍스처).
         * @details bindless 등록 관문(`IRHIDevice::registerBindlessTexture`)이 거짓이면 거절한다 — "`Ready` 를 본 뒤에 등록한다" 는 소비자 규칙을 주석이 아니라 코드로 막는다.
         *          워터마크는 `pollTransfer` 가 `Ready` 를 돌려줄 때 이미 올라가 있으므로, 규칙을 지킨 소비자는 늘 통과한다(`RHITextureTransferSerials` 가 까닭을 적는다).
         */
        [[nodiscard]] bool isFirstUploadComplete( const RHITextureTransferSerials& marks ) const;

    private:
        /** @brief 가장 최근에 발급한 시리얼입니다. */
        [[nodiscard]] uint64 getLastIssued() const { return _lastIssued.load( std::memory_order_acquire ); }

    private:
        atomic<uint64> _lastIssued;
        atomic<uint64> _watermark;
        uint32         _generation;
        atomic<uint8>  _bLost;
    };

    /**
     * @class RHITransferFenceQueue
     * @brief 제출 순서대로 쌓은 "완료 확인 대상"(Probe)을 앞에서부터 확인해 워터마크를 올립니다.
     * @tparam Probe 완료를 확인하는 값입니다(DX11 의 이벤트 쿼리, GL 의 `GLsync`, Vulkan 의 전송 작업). 이미 끝난 제출은 `isDone` 이 바로 참을 주는 Probe 로 넣습니다.
     * @details 같은 큐에서 제출한 일은 제출 순서대로 끝나므로(DX11 즉시 컨텍스트, GL 컨텍스트) 앞에서부터 확인해 연속으로 끝난 것까지 워터마크를 올린다.
     *          펜스가 제출마다 따로인 Vulkan 은 뒤의 펜스가 먼저 신호돼 보일 수 있어도 앞에서부터만 올리므로 끝나지 않은 앞 제출을 덮지 않는다.
     *          자기 뮤텍스는 잎(leaf)이다 — `enqueue` 는 백엔드 제출 락 안에서, `retireDone` 은 `isDone` 이 필요로 하는 백엔드 락(DX11 즉시 컨텍스트 락)을 이미 쥔 채로 부른다.
     */
    template <typename Probe>
    class RHITransferFenceQueue
    {
    public:
        explicit RHITransferFenceQueue( RHITransferSerials& serials )
            : _serials{ serials }
        {
        }

        RHITransferFenceQueue( const RHITransferFenceQueue& )            = delete;
        RHITransferFenceQueue& operator=( const RHITransferFenceQueue& ) = delete;

        /** @brief 시리얼을 발급하고 Probe 를 줄 끝에 넣습니다. 백엔드의 큐 제출 락 안에서, 제출을 낸 직후에 부릅니다. */
        [[nodiscard]] uint64 enqueue( Probe probe )
        {
            scoped_lock<mutex> lock{ _mutex };
            const uint64       serial = _serials.issue();
            _listEntry.push_back( Entry{ serial, std::move( probe ) } );
            return serial;
        }

        /**
         * @brief 앞에서부터 `isDone( probe )` 가 참인 동안 `retire( probe )` 로 놓고 줄에서 빼며, 마지막으로 뺀 시리얼까지 워터마크를 올립니다. 기다리지 않습니다.
         *        장치를 잃었으면 Probe 만 놓고 워터마크는 그대로입니다(`RHITransferSerials::advanceWatermark`).
         * @return 뺀 제출이 있으면 true 입니다.
         */
        template <typename IsDoneFn, typename RetireFn>
        bool retireDone( IsDoneFn&& isDone, RetireFn&& retire )
        {
            scoped_lock<mutex> lock{ _mutex };
            uint64             doneSerial{ 0 };
            while ( _listEntry.empty() == false && isDone( _listEntry.front()._probe ) )
            {
                doneSerial = _listEntry.front()._serial;
                retire( _listEntry.front()._probe );
                _listEntry.pop_front();
            }
            if ( doneSerial != 0 )
                _serials.advanceWatermark( doneSerial );
            return doneSerial != 0;
        }

        /** @brief 장치가 쉬었다(`waitIdle`). 남은 Probe 를 모두 `retire` 로 놓고 마지막 시리얼까지 워터마크를 올립니다. 대기가 실패해 장치를 잃었으면 놓기만 합니다. */
        template <typename RetireFn>
        void retireAll( RetireFn&& retire )
        {
            (void)retireDone( []( Probe& )
            { return true; }, std::forward<RetireFn>( retire ) );
        }

        /** @brief 아직 끝나지 않은 제출 수입니다. */
        [[nodiscard]] uint32 getPendingCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return static_cast<uint32>( _listEntry.size() );
        }

    private:
        struct Entry
        {
            uint64 _serial;
            Probe  _probe;
        };

        RHITransferSerials&     _serials;
        mutable mutex           _mutex;
        deque<Entry> _listEntry SW_GUARDED_BY( _mutex );
    };

    /**
     * @class RHITransferJobPool
     * @brief 펜스를 지나 놀고 있는 전송 작업(커맨드 리스트 · 버퍼 묶음)을 큐 종류(복사 큐 · 그 밖)별로 모아 다시 씁니다. DX12 · Vulkan 이 같이 씁니다.
     * @details 자기 뮤텍스는 잎(leaf)이다 — `release` 는 `RHITransferFenceQueue::retireDone` 의 회수 콜백 안에서도 부른다.
     */
    template <typename Job>
    class RHITransferJobPool
    {
    public:
        RHITransferJobPool()                                       = default;
        RHITransferJobPool( const RHITransferJobPool& )            = delete;
        RHITransferJobPool& operator=( const RHITransferJobPool& ) = delete;

        /** @brief @p bCopyQueue 쪽에서 놀던 작업 하나를 @p outJob 으로 꺼냅니다. 없으면 false 이고 @p outJob 은 그대로입니다. */
        [[nodiscard]] bool tryAcquire( bool bCopyQueue, Job& outJob )
        {
            scoped_lock<mutex> lock{ _mutex };
            vector<Job>&       listFree = bCopyQueue ? _listFreeCopy : _listFree;
            if ( listFree.empty() )
                return false;
            outJob = std::move( listFree.back() );
            listFree.pop_back();
            return true;
        }

        /** @brief 끝난 작업을 @p bCopyQueue 쪽에 돌려놓습니다. */
        void release( bool bCopyQueue, Job&& job )
        {
            scoped_lock<mutex> lock{ _mutex };
            ( bCopyQueue ? _listFreeCopy : _listFree ).push_back( std::move( job ) );
        }

        /** @brief 놀던 작업을 모두 @p outList 뒤로 옮깁니다(종료). 네이티브 해제가 잠금 밖에서 하도록 목록으로 돌려준다. */
        void takeAll( vector<Job>& outList )
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( Job& job : _listFree )
            {
                outList.push_back( std::move( job ) );
            }
            for ( Job& job : _listFreeCopy )
            {
                outList.push_back( std::move( job ) );
            }
            _listFree.clear();
            _listFreeCopy.clear();
        }

    private:
        mutex                     _mutex;
        vector<Job> _listFree     SW_GUARDED_BY( _mutex );
        vector<Job> _listFreeCopy SW_GUARDED_BY( _mutex ); ///< 복사 큐 작업
    };

    /**
     * @class RHIPendingReadbackTable
     * @brief 읽기 티켓의 결과(또는 결과를 담은 GPU 스테이징)를 시리얼로 보관합니다. 꺼내면 지워지므로 결과는 한 번만 나갑니다.
     * @tparam Payload 백엔드가 읽기 하나에 대해 들고 있는 것입니다(DX11 스테이징 텍스처, 읽어 둔 바이트 등).
     * @details `takeTextureReadback` 은 `take` 로 꺼내 쓰고, `discardTextureReadback` 은 `take` 로 꺼낸 것을 백엔드의 방식으로 놓는다(진행 중인 복사가 쓰는 스테이징은 GPU 가
     *          끝난 뒤에 해제해야 한다). 업로드 티켓은 여기에 없으므로 `take` 가 false 를 준다.
     */
    template <typename Payload>
    class RHIPendingReadbackTable
    {
    public:
        /** @brief 읽기 하나를 시리얼로 등록합니다. 같은 시리얼이 이미 있으면 안 됩니다(시리얼은 발급마다 새 값이다). */
        void add( uint64 serial, Payload payload )
        {
            scoped_lock<mutex> lock{ _mutex };
            _mapPayload.insert_or_assign( serial, std::move( payload ) );
        }

        /** @brief 등록된 읽기를 꺼내며 지웁니다. 없으면(업로드 티켓, 이미 가져감, 버림) false 입니다. */
        [[nodiscard]] bool take( uint64 serial, Payload& outPayload )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         foundIt = _mapPayload.find( serial );
            if ( foundIt == _mapPayload.end() )
                return false;
            outPayload = std::move( foundIt->second );
            _mapPayload.erase( foundIt );
            return true;
        }

        /** @brief 남은 읽기를 모두 버립니다. 결과를 담은 스테이징을 장치 종료와 함께 놓을 때 부릅니다(그 뒤의 `take` 는 false). */
        void clear()
        {
            // 잠금 밖에서 부순다: 페이로드의 소멸이 GPU 객체를 놓으며 완료 콜백을 부르면(WebGPU 매핑 콜백이 `take` · `add` 로 다시 잠근다) 같은 스레드가 자기 잠금에 걸린다.
            unordered_map<uint64, Payload> mapDropped;
            {
                scoped_lock<mutex> lock{ _mutex };
                mapDropped = std::move( _mapPayload );
                _mapPayload.clear();
            }
        }

    private:
        mutex                                      _mutex;
        unordered_map<uint64, Payload> _mapPayload SW_GUARDED_BY( _mutex );
    };
} // namespace sw
