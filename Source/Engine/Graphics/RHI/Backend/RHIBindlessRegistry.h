/**
 * @file RHIBindlessRegistry.h
 * @brief bindless 번호 공간 하나의 등록표입니다 — 번호 발급 · 생존 · 해제 대기(GPU 펜스 뒤 재사용) · 이중 해제 거절을 한 곳에서 지킵니다.
 * @details 다섯 백엔드가 같은 표(값 배열 + `IDAllocator<uint32, IDPolicy::Reuse>` + 손으로 쓴 해제 대기 상태)를 따로 쓰던 것을 모은다. 백엔드는 값의 뜻(어느 자원인가)과
 *          디스크립터 쓰기 훅(Vulkan `writeBindlessTextureSlot` · DX12 `CreateShaderResourceView`)만 맡는다.
 *          잠금은 갖지 않는다 — `RHIRetireList` 처럼 쓰는 쪽이 자기 `_bindlessMutex` 아래에서 부른다(그 잠금이 상수 버퍼 크기 표 같은 이웃 상태도 함께 지킨다).
 *          언리얼 `FD3D12BindlessDescriptorAllocator`(번호 할당 + 펜스 뒤 반납)와 Godot `RID_Owner` 의 빈 칸 재사용과 같은 자리다(기억에 의존한 비교).
 *          번호 발급기(`RHIBindlessIndexAllocator`)는 따로 둔다 — DX12 처럼 한 힙 번호 공간을 SRV · UAV 표 둘이 나누면 두 등록표가 발급기 하나를 함께 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/RHIHandle.h"
#if !defined( SW_SHIPPING )
    #include "Engine/Profiling/FrameProfilerSubsystem.h"
#endif

namespace sw
{
    /**
     * @brief 바인드리스 잠금 대기 구간 이름입니다. 장치를 세울 때 먼저 등록한다(`IRHIDevice::initialize`).
     * @details 대기가 처음 날 때만 등록하면 그 전까지 "등록되지 않은 이름" 이라, 측정 시나리오의 감시가 앞 단계가 경합을 냈는지에 따라 갈렸다.
     */
    inline constexpr const utf8* kBindlessLockWaitScope = "RT.Bindless.lockWait";

#if defined( SW_SHIPPING )
    /** @brief 백엔드 `_bindlessMutex` 의 잠금 형식입니다. 배포는 `shared_mutex` 그대로이고 대기를 재지 않는다. */
    using RHIBindlessMutex = shared_mutex;
#else
    /**
     * @brief 백엔드 `_bindlessMutex` 의 잠금 형식입니다. 먼저 한 번 시도하고, 못 얻어 기다린 시간만 `RT.Bindless.lockWait` 구간에 쌓는다(배포는 `shared_mutex` 별칭).
     * @details 잠금 자리 90 여 곳에 계측을 붙이지 않고 형식 하나에서 잰다. Tracy `TracyLockable` 도 잠금 형식이 경합을 잰다. 기다리지 않은 잠금은 구간을 열지 않는다.
     *          시도가 지면 안의 `shared_mutex::lock` 이 교착 검출기에 대기를 알린다. 시도는 기다리지 않으므로 알리지 않아도 검출이 같다.
     */
    class SW_CAPABILITY( "shared_mutex" ) RHIBindlessMutex
    {
    public:
        RHIBindlessMutex()                                     = default;
        RHIBindlessMutex( const RHIBindlessMutex& )            = delete;
        RHIBindlessMutex& operator=( const RHIBindlessMutex& ) = delete;

        void lock() SW_ACQUIRE_LOCK();
        bool try_lock() SW_TRY_ACQUIRE_LOCK( true );
        void unlock() SW_RELEASE_LOCK();
        void lock_shared() SW_ACQUIRE_SHARED_LOCK();
        bool try_lock_shared() SW_TRY_ACQUIRE_SHARED_LOCK( true );
        void unlock_shared() SW_RELEASE_SHARED_LOCK();

    private:
        shared_mutex _mutex;
    };

    // 잠금 타입 자신의 구현은 안의 잠금을 부르므로 분석하지 않는다(`mutex.h` 와 같다).
    SW_NO_THREAD_SAFETY_ANALYSIS inline void RHIBindlessMutex::lock()
    {
        if ( _mutex.try_lock() )
            return;
        SW_PROFILE_SCOPE( kBindlessLockWaitScope );
        _mutex.lock();
    }
    SW_NO_THREAD_SAFETY_ANALYSIS inline bool RHIBindlessMutex::try_lock()
    {
        return _mutex.try_lock();
    }
    SW_NO_THREAD_SAFETY_ANALYSIS inline void RHIBindlessMutex::unlock()
    {
        _mutex.unlock();
    }
    SW_NO_THREAD_SAFETY_ANALYSIS inline void RHIBindlessMutex::lock_shared()
    {
        if ( _mutex.try_lock_shared() )
            return;
        SW_PROFILE_SCOPE( kBindlessLockWaitScope );
        _mutex.lock_shared();
    }
    SW_NO_THREAD_SAFETY_ANALYSIS inline bool RHIBindlessMutex::try_lock_shared()
    {
        return _mutex.try_lock_shared();
    }
    SW_NO_THREAD_SAFETY_ANALYSIS inline void RHIBindlessMutex::unlock_shared()
    {
        _mutex.unlock_shared();
    }
#endif

    /**
     * @brief 번호 공간 하나의 산 칸 수와 그 최고 수입니다. 디스크립터 배열 크기를 정할 근거다.
     * @details 배포에도 센다. 이미 쥔 `_bindlessMutex` 아래의 정수 몇 개라 값이 싸고, 카운터로 내는 자리(`IRHIDevice::reportResourceCounts`)만 개발 구성이다.
     */
    struct RHIBindlessOccupancy
    {
        uint32 _live{ 0 };
        uint32 _peak{ 0 }; ///< 장치를 세운 뒤(`clear` 뒤) 가장 많았던 산 칸 수

        void add()
        {
            ++_live;
            if ( _live > _peak )
                _peak = _live;
        }
        void remove() { --_live; }
        /** @brief 표 둘을 한 공간으로 더합니다. 최고 수의 합은 위 한계다(두 표가 같은 때 최고였을 때만 맞다). */
        RHIBindlessOccupancy& operator+=( const RHIBindlessOccupancy& other )
        {
            _live += other._live;
            _peak += other._peak;
            return *this;
        }
    };
    /** @brief 등록표 하나의 주인 종류별 점유입니다. DX12 처럼 한 표에 텍스처 · 버퍼 SRV 가 섞여도 나눠 센다. */
    struct RHIBindlessRegistryOccupancy
    {
        RHIBindlessOccupancy _texture;
        RHIBindlessOccupancy _buffer; ///< 주인이 텍스처가 아닌 칸
    };
    /** @brief 장치의 공간별 점유입니다(`IRHIDevice::collectBindlessOccupancy`). 셰이더가 읽는 텍스처 · 버퍼 번호와 쓰기 번호(UAV)로 나눈다. */
    struct RHIBindlessSpaceOccupancy
    {
        RHIBindlessOccupancy _texture;
        RHIBindlessOccupancy _buffer;
        RHIBindlessOccupancy _uav;

        /** @brief 읽기 표 하나를 텍스처 · 버퍼 공간에 더합니다. */
        void addReadRegistry( const RHIBindlessRegistryOccupancy& registry )
        {
            _texture += registry._texture;
            _buffer += registry._buffer;
        }
        /** @brief 쓰기 표 하나를 UAV 공간에 더합니다. */
        void addUAVRegistry( const RHIBindlessRegistryOccupancy& registry )
        {
            _uav += registry._texture;
            _uav += registry._buffer;
        }
    };

    /** @brief 비운 번호를 언제 다시 내는가입니다(`RHIBindlessRegistry::release`). */
    enum class RHIBindlessReuse : uint8
    {
        Immediately, ///< 바로 빈 목록으로 — 기록 때 번호를 자원으로 푸는 백엔드(DX11 · GL · WebGPU 에뮬). 기록이 끝난 번호를 GPU 가 읽지 않는다
        AfterFence   ///< `finishRelease` 까지 대기 — GPU 가 번호로 디스크립터를 읽는 백엔드(Vulkan · DX12)
    };

    /**
     * @brief 산 칸과 그 칸이 가리키는 자원의 관계입니다(`RHIBindlessRegistry::assign`).
     * @details 등록한 번호(`registerBindlessTexture`)는 자원의 것이라 자원을 부술 때 함께 놓인다(`releaseTexture`). 예약한 번호(`reserveBindlessTextureIndex`)는
     *          번호를 받은 쪽(텍스처 캐시 항목)의 것이고 가리키는 자원은 빌린 것이다 — 로드 중 텍스처 · 누락 체커 · 진짜 텍스처로 옮겨 다니므로, 지금 가리키는
     *          자원을 부순다고 번호를 놓으면 그 번호를 쥔 머티리얼이 다른 자원이 받은 칸을 읽는다(감사 R-6). 이 번호는 받은 쪽이 `release` 로만 놓는다.
     */
    enum class RHIBindlessLink : uint8
    {
        Owned,   ///< 자원의 번호 — 주인 목록에 올라 자원을 부술 때 함께 놓인다
        Borrowed ///< 번호를 받은 쪽의 것 — 주인 목록에 오르지 않고 `release` 로만 놓인다(다시 묶어도 그대로)
    };

    /**
     * @brief 등록표 칸 하나가 어느 자원의 번호인가입니다. 버퍼 · 텍스처 핸들은 packed 값 공간이 겹치므로 종류를 따로 든다. 0 이면 그 종류의 주인이 없다.
     */
    struct RHIBindlessOwner
    {
        RHIBufferHandle  _buffer{ 0 };
        RHITextureHandle _texture{ 0 };
    };

    /** @brief 값 형식이 스스로 주인을 말하는 등록표의 주인 풀이입니다 — `TEntry::getBindlessOwner()` 를 부른다. */
    template <typename TEntry>
    struct RHIBindlessOwnerOf
    {
        RHIBindlessOwner operator()( const TEntry& entry ) const { return entry.getBindlessOwner(); }
    };
    /** @brief 값이 버퍼 핸들 그대로인 등록표의 주인 풀이입니다. */
    struct RHIBindlessBufferOwnerOf
    {
        RHIBindlessOwner operator()( RHIBufferHandle buffer ) const { return RHIBindlessOwner{ buffer, 0 }; }
    };
    /** @brief 값이 텍스처 핸들 그대로인 등록표의 주인 풀이입니다. */
    struct RHIBindlessTextureOwnerOf
    {
        RHIBindlessOwner operator()( RHITextureHandle texture ) const { return RHIBindlessOwner{ 0, texture }; }
    };

    /**
     * @brief 기록 때 번호를 자원으로 푸는 백엔드(GL · WebGPU · DX11 버퍼 · Vulkan UAV)의 칸 값입니다. 버퍼 칸이면 `_buffer`, 텍스처 · RW 텍스처 칸이면 `_texture` 다(둘 다 0 이면 빈 칸).
     * @details 뷰 · 힙 핸들을 함께 드는 백엔드(DX12 · DX11 UAV)는 이 값을 칸으로 들고 COM 뷰 · 핸들만 제 기록에 더한다. 쓰지 않는 칸은 0 으로 둔다.
     */
    struct RHIBindlessResourceEntry
    {
        RHIBufferHandle  _buffer{ 0 };
        RHITextureHandle _texture{ 0 };
        uint32           _sliceOffset{ 0 }; ///< 상수 버퍼 페이지 구간의 오프셋(감사 R-4). 크기 0 이면 버퍼 전체
        uint32           _sliceSize{ 0 };

        /** @brief 등록표가 "이 칸이 비었는가" 를 묻는 데 씁니다. */
        bool operator==( const RHIBindlessResourceEntry& other ) const
        {
            return _buffer == other._buffer && _texture == other._texture && _sliceOffset == other._sliceOffset && _sliceSize == other._sliceSize;
        }
        /** @brief 자원을 부술 때 이 칸을 찾는 주인입니다(`RHIBindlessRegistry::releaseBuffer` · `releaseTexture`). */
        RHIBindlessOwner getBindlessOwner() const { return RHIBindlessOwner{ _buffer, _texture }; }
    };

    /**
     * @class RHIBindlessIndexAllocator
     * @brief 번호 공간 하나의 발급기입니다 — 돌려받은 번호부터, 없으면 다음 새 번호(상한까지)를 냅니다. 잠금은 등록표와 같이 쓰는 쪽 것이다.
     */
    class RHIBindlessIndexAllocator
    {
    public:
        /** @brief @p firstIndex 부터 @p capacity 미만의 번호를 내는 발급기입니다(앞 번호는 DX12 null 텍스처 같은 고정 디스크립터의 자리일 수 있다). */
        explicit RHIBindlessIndexAllocator( uint32 capacity = kInvalidDescriptorIndex, uint32 firstIndex = 0 )
            : _freeIndex{}
            , _nextIndex{ firstIndex }
            , _capacity{ capacity }
        {
        }

        /** @brief 돌려받은 번호를 잊고 @p firstIndex 부터 다시 냅니다(장치를 세우거나 놓을 때). */
        void reset( uint32 firstIndex )
        {
            _freeIndex.clear();
            _nextIndex = firstIndex;
        }
        /** @brief 번호 상한을 정합니다. */
        void setCapacity( uint32 capacity ) { _capacity = capacity; }
        /** @brief 번호 하나를 냅니다. 상한에 닿았으면 false 입니다. */
        [[nodiscard]] bool tryAllocate( uint32& outIndex )
        {
            if ( _freeIndex.tryPop( outIndex ) )
                return true;
            if ( _nextIndex >= _capacity )
                return false;
            outIndex = _nextIndex++;
            return true;
        }
        /** @brief 번호를 돌려받습니다(산 칸이 아님은 부르는 등록표가 확인했다). */
        void free( uint32 index ) { _freeIndex.push( index ); }

    private:
        IDAllocator<uint32, IDPolicy::Reuse> _freeIndex;
        uint32                               _nextIndex;
        uint32                               _capacity;
    };

    /**
     * @class RHIBindlessRegistry
     * @brief 번호 → 값(`TEntry`) 표입니다. `TEntry{}` 와 같은 값이 빈 칸입니다(`==` 로 비교할 수 있어야 한다).
     * @details 칸의 상태는 셋이다: 빈 칸(빈 목록에 있다) · 산 칸(값이 있다) · 해제 대기(값은 비었지만 빈 목록에 아직 없다 — `finishRelease` 가 넣는다).
     *          해제 대기 칸은 아무에게도 다시 나가지 않으므로 GPU 가 아직 읽는 디스크립터를 새 자원이 덮지 않는다.
     *          산 칸은 주인(`TOwnerOf` 가 값에서 푼 버퍼 · 텍스처 핸들)별 번호 목록에도 오른다. 자원을 부술 때 `releaseBuffer` · `releaseTexture` 가 그 자원의
     *          번호만 놓는다 — 칸 전체를 술어로 훑던 순회를 없앤 자리다(레벨 언로드로 1 만 개를 부수면 1 만 × 칸 수 비교가 `_bindlessMutex` 아래에서 돌았다).
     *          언리얼은 뷰가 자기 bindless 핸들(`FRHIDescriptorHandle`)을 들고 해제 때 그 번호만 돌려준다. 여기서는 그 목록을 등록표가 들어, 백엔드마다 자원
     *          레코드가 따로 목록을 들다 한 표(텍스처 UAV)를 빠뜨리는 일이 생길 수 없다.
     * @code
     *     UniqueLock<RHIBindlessMutex> lock{ _bindlessMutex };
     *     const RHIDescriptorIndex index = _textureRegistry.allocate( texture );     // 꽉 차면 kInvalidDescriptorIndex
     *     if ( _textureRegistry.release( index, RHIBindlessReuse::AfterFence ) )   // 비었으면 false(이중 해제)
     *         enqueueGPURelease( [=] { lock; _textureRegistry.finishRelease( index ); }, key );
     *     _textureRegistry.releaseTexture( RHIBindlessReuse::AfterFence, texture, fnDefer ); // 텍스처를 부술 때 그 번호만
     * @endcode
     */
    template <typename TEntry, typename TOwnerOf = RHIBindlessOwnerOf<TEntry>>
    class RHIBindlessRegistry
    {
    public:
        /**
         * @brief [@p firstIndex, @p capacity) 의 번호를 내는 표를 만듭니다(디스크립터 배열 크기 — 없으면 상한 없음). 발급기는 표가 가진다.
         * @details @p firstIndex 는 한 번호 공간을 표 둘이 겹치지 않는 구간으로 나눌 때 쓴다(Vulkan UAV: RW 텍스처 배열 칸 수 미만은 텍스처, 그 위는 버퍼).
         */
        explicit RHIBindlessRegistry( uint32 capacity = kInvalidDescriptorIndex, uint32 firstIndex = 0 )
            : _listEntry{}
            , _mapBufferIndex{}
            , _mapTextureIndex{}
            , _ownAllocator{ capacity, firstIndex }
            , _pAllocator{ &_ownAllocator }
            , _firstIndex{ firstIndex }
        {
        }
        /** @brief 다른 표와 번호 공간을 나누는 표입니다. @p sharedAllocator 는 이 표보다 오래 살고, 비우기(`reset`)는 그 주인이 한다. */
        explicit RHIBindlessRegistry( RHIBindlessIndexAllocator& sharedAllocator )
            : _listEntry{}
            , _mapBufferIndex{}
            , _mapTextureIndex{}
            , _ownAllocator{}
            , _pAllocator{ &sharedAllocator }
            , _firstIndex{ 0 }
        {
        }
        RHIBindlessRegistry( const RHIBindlessRegistry& )            = delete; // 발급기 포인터가 자기 멤버를 가리킨다
        RHIBindlessRegistry& operator=( const RHIBindlessRegistry& ) = delete;

        /** @brief 모든 칸을 잊습니다. 자기 발급기면 빈 목록 · 해제 대기도 함께 잊는다(빈 목록만 남으면 다음 장치가 표 밖 번호를 낸다). 나눈 발급기는 주인이 `reset` 한다. */
        void clear()
        {
            _listEntry.clear();
            _listLink.clear();
            _mapBufferIndex.clear();
            _mapTextureIndex.clear();
            ++_changeSerial; // 0 으로 되감지 않는다 — 비우기 앞에 적어 둔 값과 같아지면 바뀐 표를 바뀌지 않았다고 본다
            if ( _pAllocator == &_ownAllocator )
                _ownAllocator.reset( _firstIndex );
            _occupancy = {};
        }

        /**
         * @brief @p entry 를 빈 칸에 넣고 번호를 줍니다. 빈 값이거나 표가 차면 kInvalidDescriptorIndex 입니다.
         * @param fnWrite 번호가 정해진 뒤, 값을 넣기 전에 디스크립터를 쓰는 훅입니다(`bool( RHIDescriptorIndex )`). false 면 칸을 바로 돌려받고 실패합니다.
         */
        template <typename FnWrite>
        [[nodiscard]] RHIDescriptorIndex allocate( const TEntry& entry, FnWrite&& fnWrite )
        {
            if ( entry == TEntry{} )
                return kInvalidDescriptorIndex;
            uint32 index{ 0 };
            if ( _pAllocator->tryAllocate( index ) == false )
                return kInvalidDescriptorIndex;
            if ( fnWrite( static_cast<RHIDescriptorIndex>( index ) ) == false )
            {
                _pAllocator->free( index );
                return kInvalidDescriptorIndex;
            }
            store( static_cast<RHIDescriptorIndex>( index ), entry, RHIBindlessLink::Owned );
            return static_cast<RHIDescriptorIndex>( index );
        }
        /**
         * @brief 발급기에서 먼저 받은 번호 @p index 에 값을 넣습니다(그 번호에 디스크립터를 먼저 만드는 쪽 — DX12 의 뷰 생성은 번호로 핸들을 계산한다).
         * @details 같은 번호가 이미 산 칸이면 덮지 않고 false 다. 발급기를 거치지 않은 번호가 들어온 결함이다. @p link 는 번호가 누구의 것인가다. 예약한 번호를
         *          살리는 쪽은 `Borrowed` 를 준다(가리키는 자원을 부숴도 놓이지 않는다). 기본값을 두지 않는다 — 부르는 쪽마다 정한다.
         */
        bool assign( RHIDescriptorIndex index, const TEntry& entry, RHIBindlessLink link )
        {
            if ( entry == TEntry{} || isLive( index ) )
                return false;
            store( index, entry, link );
            return true;
        }
        /**
         * @brief 산 칸 @p index 가 @p entry 를 가리키게 합니다(번호는 그대로 — 감사 R-6). 옛 값의 주인 목록에서 빼고 새 값의 주인 목록에 넣는다.
         * @details 값과 주인 목록을 함께 옮긴다 — `find` 로 값을 고쳐 쓰는 길을 두지 않는 까닭(주인 목록과 어긋난다)을 지킨다. 옛 자원을 부수는 일은 부르는 쪽이다
         *          (그 파괴는 옛 주인의 목록에 이 번호가 없으므로 번호를 놓지 않는다). 언리얼 `RHIUpdateTextureReference`, Godot `texture_replace` 와 같은 자리다.
         * @return 산 칸이 아니거나 빈 값이면 false 이고 아무것도 바꾸지 않는다.
         */
        bool rebind( RHIDescriptorIndex index, const TEntry& entry, TEntry* pOutPrevious = nullptr )
        {
            if ( entry == TEntry{} || isLive( index ) == false )
                return false;
            if ( pOutPrevious != nullptr )
                *pOutPrevious = _listEntry[index];
            const RHIBindlessLink  link          = getLink( index ); // 다시 묶어도 번호의 주인은 그대로다
            const RHIBindlessOwner previousOwner = TOwnerOf{}( _listEntry[index] );
            if ( link == RHIBindlessLink::Owned )
            {
                unlinkOwner( _mapBufferIndex, previousOwner._buffer, index );
                unlinkOwner( _mapTextureIndex, previousOwner._texture, index );
            }
            store( index, entry, link );
            return true;
        }
        /**
         * @brief 번호 하나만 받습니다(값은 넣지 않는다 — 산 칸이 아니다). 표가 차면 kInvalidDescriptorIndex 입니다.
         * @details 번호 예약(`IRHIDevice::reserveBindlessTextureIndex`)이 쓴다 — 칸 값은 그대로라 기록 경로가 읽는 상태를 바꾸지 않는다. 뒤에 `assign` 이 값을 넣는다.
         */
        [[nodiscard]] RHIDescriptorIndex reserveIndex()
        {
            uint32 index{ 0 };
            return _pAllocator->tryAllocate( index ) ? static_cast<RHIDescriptorIndex>( index ) : kInvalidDescriptorIndex;
        }
        /** @brief 디스크립터를 쓰지 않는 백엔드의 `allocate` 입니다. */
        [[nodiscard]] RHIDescriptorIndex allocate( const TEntry& entry )
        {
            return allocate( entry, []( RHIDescriptorIndex )
            { return true; } );
        }

        /**
         * @brief 산 칸 @p index 를 비웁니다. @p reuse 가 AfterFence 면 `finishRelease` 까지 번호를 다시 내지 않습니다.
         * @return 비웠으면 true 입니다. 범위 밖 · 이미 빈 칸(이중 해제 · 다른 공간의 번호)은 false 이고 아무것도 바꾸지 않는다 — 빈 목록에 두 번 들어가면 한 번호가 두 자원에 나간다.
         */
        bool release( RHIDescriptorIndex index, RHIBindlessReuse reuse, TEntry* pOutEntry = nullptr )
        {
            if ( isLive( index ) == false )
                return false;
            if ( pOutEntry != nullptr )
                *pOutEntry = _listEntry[index];
            if ( getLink( index ) == RHIBindlessLink::Owned )
            {
                const RHIBindlessOwner owner = TOwnerOf{}( _listEntry[index] );
                unlinkOwner( _mapBufferIndex, owner._buffer, index );
                unlinkOwner( _mapTextureIndex, owner._texture, index );
            }
            findOccupancy( _listEntry[index] ).remove();
            _listEntry[index] = TEntry{};
            _listLink[index]  = static_cast<uint8>( RHIBindlessLink::Owned );
            ++_changeSerial;
            if ( reuse == RHIBindlessReuse::Immediately )
                _pAllocator->free( index );
            return true;
        }
        /** @brief AfterFence 로 비운 칸을 빈 목록에 넣습니다(펜스가 지난 뒤 — 해제 큐 콜백이 잠금 아래에서 부른다). */
        void finishRelease( RHIDescriptorIndex index ) { _pAllocator->free( index ); }

        /** @brief 버퍼 @p buffer 의 산 칸을 모두 비우고 칸마다 @p fnReleased( index ) 를 부릅니다(버퍼를 부술 때). 주인 목록만 보므로 칸 수와 무관하다. */
        template <typename FnReleased>
        void releaseBuffer( RHIBindlessReuse reuse, RHIBufferHandle buffer, FnReleased&& fnReleased )
        {
            releaseOwned( _mapBufferIndex, buffer, reuse, fnReleased );
        }
        /** @brief 텍스처 @p texture 의 산 칸을 모두 비우고 칸마다 @p fnReleased( index ) 를 부릅니다(텍스처를 부술 때). 빌린 칸(`RHIBindlessLink::Borrowed`)은 놓지 않는다. */
        template <typename FnReleased>
        void releaseTexture( RHIBindlessReuse reuse, RHITextureHandle texture, FnReleased&& fnReleased )
        {
            releaseOwned( _mapTextureIndex, texture, reuse, fnReleased );
        }

        /** @brief @p index 가 산 칸인지 봅니다. */
        bool isLive( RHIDescriptorIndex index ) const { return index < _listEntry.size() && ( _listEntry[index] == TEntry{} ) == false; }
        /** @brief 산 칸의 값입니다. 산 칸이 아니면 nullptr 입니다. 고쳐 쓰는 길은 두지 않는다 — 값을 바꾸면 주인 목록과 어긋난다. */
        const TEntry* find( RHIDescriptorIndex index ) const { return isLive( index ) ? &_listEntry[index] : nullptr; }
        /** @brief 산 칸마다 @p fn( index, const TEntry& ) 를 부릅니다. */
        template <typename Fn>
        void forEachLive( Fn&& fn ) const
        {
            for ( uint32 index = 0; index < _listEntry.size(); ++index )
            {
                if ( ( _listEntry[index] == TEntry{} ) == false )
                    fn( static_cast<RHIDescriptorIndex>( index ), _listEntry[index] );
            }
        }
        /** @brief 산 칸의 값을 돌려주고, 아니면 빈 값입니다. */
        TEntry get( RHIDescriptorIndex index ) const { return isLive( index ) ? _listEntry[index] : TEntry{}; }
        /** @brief 칸 값이 바뀐 횟수입니다(넣기 · 다시 묶기 · 비우기마다 오른다). 같으면 그 사이 어느 번호도 다른 자원을 가리키게 되지 않았다 — 기록 쪽 메모가 이것으로 다시 풀지 정한다. */
        uint64 getChangeSerial() const { return _changeSerial; }
        /** @brief 칸 수(산 칸 · 빈 칸 · 해제 대기 모두)입니다. 번호는 이보다 작다. */
        uint32 getSlotCount() const { return static_cast<uint32>( _listEntry.size() ); }
        /** @brief 버퍼 @p buffer 의 산 칸 수입니다. */
        uint32 getBufferIndexCount( RHIBufferHandle buffer ) const { return countOwned( _mapBufferIndex, buffer ); }
        /** @brief 산 칸 @p index 가 누구의 번호인가입니다(산 칸이 아니면 `Owned`). */
        RHIBindlessLink getLink( RHIDescriptorIndex index ) const { return index < _listLink.size() ? static_cast<RHIBindlessLink>( _listLink[index] ) : RHIBindlessLink::Owned; }
        /** @brief 텍스처 @p texture 의 산 칸 수입니다(빌린 칸은 세지 않는다). */
        uint32 getTextureIndexCount( RHITextureHandle texture ) const { return countOwned( _mapTextureIndex, texture ); }
        /** @brief 주인 종류별 산 칸 수와 최고 수입니다. 장치가 `_bindlessMutex` 아래에서 읽어 프레임마다 카운터로 낸다(`IRHIDevice::reportResourceCounts`). */
        const RHIBindlessRegistryOccupancy& getOccupancy() const { return _occupancy; }

    private:
        template <typename Handle>
        using OwnerIndexMap = unordered_map<Handle, vector<RHIDescriptorIndex>>;

        RHIBindlessOccupancy& findOccupancy( const TEntry& entry ) { return TOwnerOf{}( entry )._texture != nullptr ? _occupancy._texture : _occupancy._buffer; }

        void store( RHIDescriptorIndex index, const TEntry& entry, RHIBindlessLink link )
        {
            ++_changeSerial;
            if ( index >= _listEntry.size() )
            {
                _listEntry.resize( index + 1 );
                _listLink.resize( index + 1, static_cast<uint8>( RHIBindlessLink::Owned ) );
            }
            if ( isLive( index ) ) // `rebind` 는 산 칸을 덮는다. 옛 값의 종류에서 뺀다
                findOccupancy( _listEntry[index] ).remove();
            findOccupancy( entry ).add();
            _listEntry[index] = entry;
            _listLink[index]  = static_cast<uint8>( link );
            if ( link == RHIBindlessLink::Borrowed )
                return; // 빌린 칸은 주인 목록에 오르지 않는다 — 가리키는 자원을 부숴도 놓이지 않는다
            const RHIBindlessOwner owner = TOwnerOf{}( entry );
            if ( owner._buffer != nullptr )
                _mapBufferIndex[owner._buffer].push_back( index );
            if ( owner._texture != nullptr )
                _mapTextureIndex[owner._texture].push_back( index );
        }
        template <typename Handle>
        static void unlinkOwner( OwnerIndexMap<Handle>& map, Handle key, RHIDescriptorIndex index )
        {
            if ( key == nullptr )
                return;
            const auto it = map.find( key );
            if ( it == map.end() )
                return; // `releaseOwned` 가 목록을 먼저 떼어 간 주인이다
            vector<RHIDescriptorIndex>& listIndex = it->second;
            for ( size_t at = 0; at < listIndex.size(); ++at )
            {
                if ( listIndex[at] != index )
                    continue;
                listIndex[at] = listIndex.back();
                listIndex.pop_back();
                break;
            }
            if ( listIndex.empty() )
                map.erase( key );
        }
        template <typename Handle, typename FnReleased>
        void releaseOwned( OwnerIndexMap<Handle>& map, Handle key, RHIBindlessReuse reuse, FnReleased& fnReleased )
        {
            if ( key == nullptr )
                return;
            const auto it = map.find( key );
            if ( it == map.end() )
                return;
            // 목록을 떼어 낸 뒤 놓는다 — `release` 가 같은 지도를 고치므로(swap-and-pop) 지도 안의 목록을 돌며 놓지 않는다.
            const vector<RHIDescriptorIndex> listIndex = std::move( it->second );
            map.erase( key );
            for ( const RHIDescriptorIndex index : listIndex )
            {
                if ( release( index, reuse ) )
                    fnReleased( index );
            }
        }
        template <typename Handle>
        static uint32 countOwned( const OwnerIndexMap<Handle>& map, Handle key )
        {
            const auto it = map.find( key );
            return it == map.end() ? 0 : static_cast<uint32>( it->second.size() );
        }

    private:
        vector<TEntry>                  _listEntry;
        vector<uint8>                   _listLink;        ///< 칸마다 `RHIBindlessLink`(`_listEntry` 와 같은 길이)
        OwnerIndexMap<RHIBufferHandle>  _mapBufferIndex;  ///< 버퍼 → 그 버퍼의 산 칸 번호들
        OwnerIndexMap<RHITextureHandle> _mapTextureIndex; ///< 텍스처 → 그 텍스처의 산 칸 번호들
        RHIBindlessIndexAllocator       _ownAllocator;
        RHIBindlessIndexAllocator*      _pAllocator;        ///< 자기 발급기 또는 다른 표와 나누는 발급기
        uint32                          _firstIndex;        ///< 자기 발급기가 내는 첫 번호(`clear` 가 여기로 되감는다)
        uint64                          _changeSerial{ 0 }; ///< `getChangeSerial`
        RHIBindlessRegistryOccupancy    _occupancy;
    };
} // namespace sw
