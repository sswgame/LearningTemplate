/**
 * @file TextureStreamingPolicy.h
 * @brief 텍스처 밉 스트리밍의 값과 계산입니다 — 요구(`TextureStreamingDemand` · `TextureStreamingRound`), 풀 예산(`TextureStreamingPool`), 무엇을 올리고 내릴지 정하는 정책(`TextureStreamingPolicy`).
 * @details 줄과 GPU 텍스처를 모르는 순수 계산이라 장치 없이 테스트한다. 줄과 읽기는 캐시(`TextureCache::updateStreaming`)가 돌린다.
 *          규칙: docs/agents/Rendering.md "렌더 · RHI 결정". 언리얼 `FRenderAssetStreamingManager` 의 wanted mip · 풀 예산, 유니티 Mipmap Streaming 의 메모리 예산 자리다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TextureStreamingSettings;

    /**
     * @brief 한 프레임에 텍스처 하나가 받은 스트리밍 요구입니다(`TextureCache::recordStreamingDemand`) — 화면 크기와, 그 메시 자리의 스트리밍 우선순위(셀 로드와 같은 값).
     * @details 위쪽 밉 줄은 우선순위가 급한 것 → 화면에서 큰 것 차례다(언리얼 텍스처 스트리머의 wanted mip 에 World Partition 스트리밍 소스 우선순위를 앞에 둔 꼴).
     */
    struct TextureStreamingDemand
    {
        float32  _screenSize{ 0.0f };           ///< 가장 큰 뷰의 화면 크기 × UV 밀도(`TextureStreamingSubsystem`) — 클수록 위쪽 밉을 먼저
        Priority _priority{ Priority::Lowest }; ///< 그 메시 자리를 덮는 스트리밍 소스 중 가장 급한 것(`SceneStreamingSubsystem::Grid::computePriorityAt`)

        /** @brief 같은 텍스처를 여럿이 알리면 큰 화면 크기와 급한 우선순위를 남깁니다. */
        void merge( const TextureStreamingDemand& other )
        {
            _screenSize = _screenSize > other._screenSize ? _screenSize : other._screenSize;
            _priority   = other._priority > _priority ? other._priority : _priority;
        }

        /** @brief 열쇠 @p cacheKey 의 요구에 @p demand 를 합칩니다. 처음 보는 열쇠만 글을 만듭니다. */
        static void mergeInto( unordered_map<string, TextureStreamingDemand>& inoutMapDemand, string_view cacheKey, const TextureStreamingDemand& demand );
        /**
         * @brief 다음 프레임(바퀴)의 요구를 받도록 표를 되돌립니다. 지난번에 알림이 있던 열쇠는 남겨(글을 다시 만들지 않는다) 요구만 지우고, 없던 열쇠는 지웁니다.
         * @details 남은 빈 요구(화면 크기 0)는 `merge` 의 항등원이고, 읽는 쪽은 "알림 없음" 으로 본다.
         */
        static void resetTable( unordered_map<string, TextureStreamingDemand>& inoutMapDemand );

        static constexpr uint32 kRoundFrames           = 4;    ///< 요구 한 바퀴(모든 프리미티브의 화면 크기 재기)를 나누는 프레임 수
        static constexpr uint32 kMaxPrimitivesPerFrame = 2048; ///< 한 프레임에 재는 프리미티브 수의 상한. 넘는 씬은 바퀴가 `kRoundFrames` 보다 길다
        /**
         * @brief 요구 한 바퀴에서 이번 프레임에 잴 프리미티브 수입니다(`TextureStreamingRound`). 올림 나누기라 `kRoundFrames` 프레임에 끝나고, `kMaxPrimitivesPerFrame` 을 넘지 않습니다.
         * @details @p bWholeRound 면 나누지 않고 상한까지 잰다 — 첫 바퀴(요구를 늦추지 않는다)와 결정적 실행(캡처가 나누기 전과 같은 프레임에 요구를 받는다)이다.
         */
        static uint32 computeSliceCount( uint32 primitiveCount, bool bWholeRound )
        {
            const uint32 quarter = primitiveCount / kRoundFrames + ( primitiveCount % kRoundFrames != 0 ? 1u : 0u );
            const uint32 wanted  = bWholeRound ? primitiveCount : quarter;
            return wanted < kMaxPrimitivesPerFrame ? wanted : kMaxPrimitivesPerFrame;
        }
    };

    /**
     * @brief 프레임에 나눠 재는 텍스처 요구의 바퀴입니다(`TextureStreamingSubsystem`) — 잴 구간과, 알리는 요구를 듭니다.
     * @details 올라가는 요구는 잰 프레임에 바로 알리고, 내려가는 요구만 바퀴 끝에 반영합니다. 바퀴 끝에만 알리면 새로 보이는 텍스처가 낡은 요구로 내려가거나 늦게 올라갑니다.
     */
    struct SW_API TextureStreamingRound
    {
        /** @brief 이번 프레임에 잴 칸 [`_begin`, `_begin` + `_count`) 입니다. */
        struct Slice
        {
            uint32 _begin{ 0 };
            uint32 _count{ 0 };
        };

        unordered_map<string, TextureStreamingDemand> _mapRound;     ///< 진행 중인 바퀴의 텍스처 캐시 열쇠별 요구
        unordered_map<string, TextureStreamingDemand> _mapPublished; ///< 알리는 요구 — 지난 바퀴에 이번 바퀴의 더 큰 요구를 합친 것
        uint32                                        _cursor{ 0 };  ///< 다음에 잴 칸
        uint32                                        _slotCount{ 0 };
        bool                                          _bFirstRound{ true }; ///< 비운 뒤 칸이 있는 바퀴를 아직 끝내지 않았다

        /** @brief 칸 @p slotCount 개 가운데 이번 몫을 정합니다. @p bFinishEachFrame(결정적 실행)이면 나누지 않고 상한까지 잽니다. */
        [[nodiscard]] Slice beginSlice( uint32 slotCount, bool bFinishEachFrame );
        /** @brief 이번 몫에서 잰 요구를 바퀴와 알리는 요구에 함께 합칩니다. */
        void record( string_view cacheKey, const TextureStreamingDemand& demand );
        /** @brief 몫을 마칩니다. 바퀴가 끝났으면 그 바퀴의 값이 알리는 요구가 됩니다. */
        void endSlice();
        /** @brief 뷰 컷 — 다음 몫이 처음부터 모든 칸을 잽니다(옛 시점의 차례를 잇지 않는다). 알리는 요구는 둡니다. */
        void restart()
        {
            _cursor      = 0;
            _bFirstRound = true;
        }
        /** @brief 진행 중인 바퀴와 알리는 요구를 버립니다. */
        void clear();
    };

    /**
     * @class TextureStreamingReservation
     * @brief 위쪽 밉까지 올라간 텍스처 하나가 풀에서 쥔 바이트입니다. 사라지면(텍스처 항목을 지우거나 비울 때) 풀에 돌려준다 — 지우는 자리마다 손으로 빼지 않는다.
     */
    class SW_API TextureStreamingReservation
    {
    public:
        TextureStreamingReservation() = default;
        TextureStreamingReservation( atomic<uint64>& usedBytes, uint64 bytes );
        ~TextureStreamingReservation();
        TextureStreamingReservation( TextureStreamingReservation&& other ) noexcept;
        TextureStreamingReservation& operator=( TextureStreamingReservation&& other ) noexcept;
        TextureStreamingReservation( const TextureStreamingReservation& )            = delete;
        TextureStreamingReservation& operator=( const TextureStreamingReservation& ) = delete;

        /** @brief 쥔 바이트입니다(비었으면 0). */
        uint64 getBytes() const { return _bytes; }

    private:
        /** @brief 쥔 바이트를 풀에 돌려주고 비웁니다. */
        void reset();

    private:
        atomic<uint64>* _pUsedBytes{ nullptr };
        uint64          _bytes{ 0 };
    };

    /**
     * @class TextureStreamingReservationSlot
     * @brief 텍스처 항목 하나가 풀에서 쥔 예약과, 밉을 바꾸는 동안 함께 쥔 새 크기의 예약입니다(올리기 · 내리기 — R6-6).
     * @details 바꾸기가 실패하면 텍스처는 옛 크기 그대로이므로 옛 예약을 그대로 둔다(`abandonChange`) — 0 으로 돌리면 풀이 실제보다 작게 센다. 성공하면 새 예약이 옛 예약을 밀어낸다.
     *          바꾸는 동안은 두 크기를 함께 센다(올리기는 그만큼 보수적으로 예산을 본다, 내리기는 예산을 보지 않는다 — 작아진다).
     */
    REFLECT( DevReflect )
    class SW_API TextureStreamingReservationSlot
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 바꾸기를 시작합니다 — 새 크기의 예약 @p pending 을 함께 쥔다. */
        void beginChange( TextureStreamingReservation pending ) { _pending = std::move( pending ); }
        /** @brief 바꿨다 — 새 예약이 옛 예약을 대신한다(옛 바이트는 풀에 돌아간다). */
        void commitChange() { _current = std::move( _pending ); }
        /** @brief 바꾸지 못했다 — 새 예약만 돌려주고 옛 예약(실제 크기)은 그대로 둔다. */
        void abandonChange() { _pending = TextureStreamingReservation{}; }

    private:
        PROPERTY( NoSave )
        TextureStreamingReservation _current;
        TextureStreamingReservation _pending;
    };

    /**
     * @class TextureStreamingPool
     * @brief 밉 스트리밍이 위쪽 밉으로 올린 텍스처의 바이트 합과 예산입니다(언리얼 `r.Streaming.PoolSize` · 유니티 Mipmap Streaming 의 메모리 예산 자리).
     * @details 예산(`TextureStreamingSettings::_poolMegabytes`)을 넘는 승급은 예약을 받지 못한다 — 그 텍스처는 아래쪽 밉 그대로다. 예약은 텍스처 항목이 쥐고
     *          항목이 사라질 때 돌려준다. 첫 로드의 아래쪽 밉 · 렌더 텍스처 · CPU 텍스처는 세지 않는다(풀 밖이다).
     */
    class SW_API TextureStreamingPool
    {
    public:
        TextureStreamingPool();
        ~TextureStreamingPool();
        TextureStreamingPool( const TextureStreamingPool& )            = delete;
        TextureStreamingPool& operator=( const TextureStreamingPool& ) = delete;

        /** @brief @p bytes 를 더해도 @p budgetBytes 이하면 예약을 돌려줍니다. 넘으면 없습니다(그 승급은 하지 않는다). */
        [[nodiscard]] optional<TextureStreamingReservation> tryReserve( uint64 bytes, uint64 budgetBytes );
        /** @brief 지금 예약된 바이트 합입니다. */
        uint64 getUsedBytes() const { return _usedBytes.load( std::memory_order_acquire ); }

    private:
        atomic<uint64> _usedBytes; ///< 예약이 사라질 때 직접 뺀다 — 예약보다 오래 산다(텍스처 항목보다 먼저 만들고 뒤에 없앤다)
    };

    /** @brief 텍스처 하나의 스트리밍 상태입니다. 밉 번호 0 이 가장 크다. */
    struct TextureStreamingCandidate
    {
        uint32 _mipCount{ 0 };
        uint32 _residentFirstMip{ 0 };  ///< 지금 GPU 에 있는 가장 큰 밉
        uint32 _wantedFirstMip{ 0 };    ///< 화면 크기에서 구한, 필요한 가장 큰 밉
        uint32 _idleFrames{ 0 };        ///< 화면 크기를 알리지 않은 프레임 수
        uint32 _framesSinceChange{ 0 }; ///< 밉을 마지막으로 바꾼 뒤 지난 프레임 수 — `TextureStreamingSettings::_minFramesBetweenChanges` 보다 적으면 이번에 고르지 않는다
        uint64 _topMipBytes{ 0 };       ///< 밉 0 하나의 바이트(아래 밉은 넷에 하나씩 줄어든다)

        /** @brief 가장 큰 밉이 @p firstMip 일 때 GPU 에 있는 바이트입니다(@p firstMip 부터 끝 밉까지). */
        [[nodiscard]] uint64 computeResidentBytes( uint32 firstMip ) const;
    };

    /** @brief 바꿀 텍스처 하나입니다 — 목록 번호와 새로 둘 가장 큰 밉. 바뀌지 않는 텍스처는 결정에 들지 않는다. */
    struct TextureStreamingDecision
    {
        uint32 _candidateIndex{ 0 };
        uint32 _targetFirstMip{ 0 };
    };

    /** @brief 밉 올리기 줄 원소 하나의 정렬 키입니다(`TextureStreamingPolicy::sortUpgradeOrder`). 줄을 정렬하기 전에 한 번 채운다 — 비교마다 키 글로 표를 찾지 않는다. */
    struct TextureUpgradeOrderKey
    {
        uint32   _queueIndex{ 0 };              ///< 줄 안의 원래 번호
        float32  _screenSize{ 0.0f };           ///< 이번 프레임 알림의 화면 크기(알림이 없으면 0)
        Priority _priority{ Priority::Lowest }; ///< 이번 프레임 알림의 우선순위(알림이 없으면 `Lowest`)
        bool     _bDemotion{ false };           ///< 이번에 내리기로 한 텍스처
    };

    /**
     * @class TextureStreamingPolicy
     * @brief 예산 안에서 무엇을 올리고 내릴지 정합니다.
     * @details 규칙:
     *          - 유휴 프레임이 `TextureStreamingSettings::_idleFramesBeforeRelease` 이상이면 필요한 밉은 가장 작은 밉이다(보이지 않는다).
     *          - 예산을 넘으면(엄격히 큼) 화면에서 작은 것(필요한 밉 번호가 큰 것) → 오래 안 보인 것 순으로 내린다. 하나는 필요한 밉까지, 이미 필요한 만큼이면 한 밉씩 — 예산 아래가 되면 멈춘다.
     *          - 예산 아래면 화면에서 큰 것부터 필요한 밉까지 올린다. 올려서 예산에서 여유(`_promoteBudgetMarginPercent`)를 뺀 선을 넘는 것은 올리지 않는다 — 내린 직후 같은 텍스처를 다시 올려
     *            경계에서 흔들리지 않는다(내리기 선과 올리기 선 사이가 띠다).
     *          - 밉을 바꾼 지 `_minFramesBetweenChanges` 프레임이 안 된 텍스처는 올리지도 내리지도 않는다(바이트는 센다).
     *          바이트는 밉마다 넷에 하나씩 준다고 본다(블록 압축의 끝 밉 올림은 무시한다 — 순서 판단에는 충분하다).
     */
    class SW_API TextureStreamingPolicy
    {
    public:
        /** @brief @p listCandidate 를 보고 바꿀 것을 @p outListDecision 에 채웁니다(지우고 채운다). @p residentBytes 는 지금 풀에 든 바이트 합입니다. */
        static void decide( vector_reference<const TextureStreamingCandidate> listCandidate, uint64 residentBytes, uint64 budgetBytes, const TextureStreamingSettings& config,
                            vector<TextureStreamingDecision>& outListDecision );
        /**
         * @brief 화면이 텍스처 가로에 요구하는 텍셀 수 @p requiredTexels 로 필요한 가장 큰 밉을 구합니다 — 너비가 그보다 작아지지 않는 가장 작은 밉이다(R6-6).
         * @details 밉 0 너비 @p topWidth, 밉 수 @p mipCount. 요구가 0 이하이면 가장 작은 밉이다. 언리얼 `FStreamingRenderAsset::GetWantedMipsFromSize` 자리(화면 텍셀 크기 → 밉 수).
         */
        [[nodiscard]] static uint32 computeWantedFirstMip( uint32 topWidth, uint32 mipCount, float32 requiredTexels );
        /**
         * @brief 밉 올리기 줄의 차례를 정합니다 — 내리기 먼저, 그다음 급한 우선순위(큰 값), 같으면 화면에서 큰 것. 같은 키끼리는 원래 차례를 지킨다(안정 정렬).
         * @details 내리기가 풀을 비워야 올리기가 들어온다. 우선순위는 셀 로드와 같은 값이다(언리얼 텍스처 스트리머의 wanted mip 앞에 스트리밍 소스 우선순위를 둔 꼴).
         */
        static void sortUpgradeOrder( vector<TextureUpgradeOrderKey>& inoutListKey );
    };
} // namespace sw
