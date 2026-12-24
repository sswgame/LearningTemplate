/**
 * @file VirtualShadowClipmap.h
 * @brief 방향광 가상 그림자 맵의 CPU 규칙입니다. 클립맵 페이지의 주소 · 요청 · 할당(LRU) · 무효화를 GPU 없이 정합니다.
 * @details 언리얼 Virtual Shadow Maps 의 클립맵(레벨마다 범위가 두 배, 페이지를 캐시하고 새 페이지만 그린다)과 같은 자리다. 페이지는 빛 공간의 고정 격자라
 *          카메라가 움직여도 같은 월드 페이지의 텍셀 자리가 그대로다. 페이지에는 정적 메시만 담고 움직이는 메시는 캐스케이드가 맡는다.
 *          페이지 후보는 카메라 절두체의 빛 공간 AABB 이고, 고운 레벨은 그 가운데 지난 프레임 깊이 타일(HZB 컴퓨트가 낸 타일마다의 최소 · 최대 깊이를 되읽은
 *          `OcclusionTileSnapshot`)이 덮는 페이지만 요청한다. 되읽기가 늦어 막 드러난 자리는 거친 레벨이 채운다. 가장 거친 레벨은 거르지 않는다(`isActive`).
 *          풀(`kPoolSlotCount`)에 요청이 넘치면 고운 레벨부터 빼 해상도를 낮춘다(`computeResolutionBias`, 언리얼 VSM 의 ResolutionLodBias 자리).
 *          점 · 스팟은 페이지로 나누지 않는다: 타일 아틀라스와 `ShadowCache` 가 정적 깊이를 캐시한다(유니티 HDRP cached shadow map · Godot 섀도 아틀라스와 같은 방식).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    struct GPULight;
    struct OcclusionTileSnapshot;

    /** @brief 이번 프레임의 클립맵 입력입니다. */
    struct VirtualShadowInput
    {
        float4x4 _lightViewProj{};        ///< 주 방향광의 뷰-투영. 축(오른쪽 · 위 · 빛 방향)만 쓴다
        float4x4 _cameraViewProj{};       ///< 주 시점 카메라
        float3   _cameraPosition{};       ///< 주 시점 카메라의 위치(레벨 창의 중심)
        float32  _shadowDistance{ 0.0f }; ///< 그림자가 닿는 뷰 깊이
        uint64   _staticGeneration{ 0 };  ///< 정적 그림자 세대(`GPUScene::getStaticShadowGeneration`)
        /// @brief 주 시점의 지난 프레임 깊이 타일입니다. nullptr(가림 판정 꺼짐 · 첫 프레임 · 컷)이면 절두체 AABB 를 모두 요청한다.
        const OcclusionTileSnapshot* _pDepthTiles{ nullptr };
    };

    /** @brief 이번 프레임에 그릴 페이지 하나입니다. */
    struct VirtualShadowPageDraw
    {
        float4x4 _viewProj{};
        int32    _pageX{ 0 }; ///< 빛 공간 페이지 번호(레벨의 격자)
        int32    _pageY{ 0 };
        uint32   _level{ 0 };
        uint32   _cellX{ 0 }; ///< 풀 안의 칸
        uint32   _cellY{ 0 };
    };

    /**
     * @class VirtualShadowClipmap
     * @brief 클립맵의 페이지 표와 풀 할당을 가집니다. 렌더 스레드가 프레임마다 한 번 `update` 합니다.
     * @details 레벨 L 의 요청 거리는 `shadowDistance / 2^(3-L)` 이고 창은 `kWindowPages` 페이지(그 거리의 네 배)입니다. 가장 거친 레벨은 상한 없이 그 프레임에
     *          모두 그리고, 고운 레벨은 프레임마다 `kFinePagesPerFrame` 개까지다. 가장 거친 레벨의 요청이 모두 풀에 있을 때만 `isActive` 다(그때만 캐스케이드가
     *          움직이는 메시만 그려도 정적 그림자가 빠지지 않는다). 셰이더의 읽는 쪽은 lighting.hlsli 의 `Shadow::sampleVirtualPages` 다.
     */
    class SW_API VirtualShadowClipmap
    {
    public:
        static constexpr uint32 kLevelCount        = 4;
        static constexpr uint32 kWindowPages       = 16;
        static constexpr uint32 kPageTexels        = 256;
        static constexpr uint32 kBorderTexels      = 4; ///< 필터가 옆 칸을 읽지 않게 페이지 둘레에 더 그리는 텍셀
        static constexpr uint32 kInnerTexels       = kPageTexels - 2 * kBorderTexels;
        static constexpr uint32 kPoolPages         = 16; ///< 풀 한 변의 칸 수
        static constexpr uint32 kPoolResolution    = kPoolPages * kPageTexels;
        static constexpr uint32 kPoolSlotCount     = kPoolPages * kPoolPages;
        static constexpr uint32 kFinePagesPerFrame = 16;
        static constexpr uint32 kTableEntryCount   = kLevelCount * kWindowPages * kWindowPages;
        static constexpr uint32 kFloatsPerElement  = 20; ///< 라이트 버퍼 원소 하나(float4 다섯)
        static constexpr uint32 kHeaderElements    = 2;
        static constexpr uint32 kElementCount      = kHeaderElements + ( kTableEntryCount + kFloatsPerElement - 1 ) / kFloatsPerElement;

        VirtualShadowClipmap();

        /** @brief 요청할 페이지를 고르고 풀 칸을 나눠 이번 프레임에 그릴 페이지(`getPageDraws`)를 정합니다. */
        void update( const VirtualShadowInput& input );
        /** @brief 캐시를 버립니다(풀 텍스처를 새로 만들었거나 그림자를 끌 때). */
        void invalidate();
        /** @brief 이번 프레임에 그린 페이지에 빠진 배치가 있다고 적습니다(PSO 를 만드는 중) — 다음 `update` 가 다시 그립니다. */
        void markIncomplete();

        /** @brief 가장 거친 레벨의 요청이 모두 풀에 있으면 true 입니다. */
        bool                                 isActive() const { return _bActive == SW_TRUE; }
        const vector<VirtualShadowPageDraw>& getPageDraws() const { return _listPageDraw; }
        /** @brief 레벨 @p level 에서 이번 프레임에 그리는 페이지를 모두 덮는 뷰-투영(컬링용)입니다. 그 레벨에 그릴 것이 없으면 false 입니다. */
        [[nodiscard]] bool tryMakeLevelCullViewProj( uint32 level, float4x4& outViewProj ) const;
        /** @brief 셰이더가 읽는 머리 · 페이지 표 `kElementCount` 원소를 덧붙입니다. @p poolTextureIndex 는 풀의 bindless SRV 번호입니다. */
        void appendElements( uint32 poolTextureIndex, vector<GPULight>& inoutList ) const;

        uint32 getResidentPageCount() const { return static_cast<uint32>( _mapSlot.size() ); }
        /** @brief 빛 공간 페이지 (@p pageX, @p pageY) 가 풀에 있는지입니다. */
        bool isPageResident( uint32 level, int32 pageX, int32 pageY ) const { return _mapSlot.find( makeKey( level, pageX, pageY ) ) != _mapSlot.end(); }
        /** @brief 레벨 @p level 의 페이지 한 변(월드 단위, 테두리 제외)입니다. */
        static float32 computePageWorldSize( uint32 level, float32 shadowDistance );
        /**
         * @brief 요청을 빼는 고운 레벨 수입니다(0 = 모두 요청). 레벨 @p bias 부터의 요청 합이 풀에 들 때까지 올립니다.
         * @details 내릴 때는 한 단계 고운 쪽의 합이 풀의 3/4 이하일 때만 한 단계씩이다 — 경계에서 오르내리지 않는다. 가장 거친 레벨은 빼지 않습니다.
         * @param arrRequestCount 레벨(0 = 가장 고움)마다 이번 프레임이 원하는 페이지 수
         */
        [[nodiscard]] static uint32 computeResolutionBias( const array<uint32, kLevelCount>& arrRequestCount, uint32 previousBias );
        /** @brief 지난 `update` 가 뺀 고운 레벨 수입니다. */
        uint32 getResolutionBias() const { return _resolutionBias; }

    private:
        struct PageRequest
        {
            int32  _pageX{ 0 };
            int32  _pageY{ 0 };
            uint32 _level{ 0 };
        };

        struct PoolSlot
        {
            PageRequest _page{};
            uint64      _lastUsedFrame{ 0 };
            bool        _bUsed{ false };
        };

        struct Level
        {
            float32 _pageSize{ 0.0f };
            int32   _originX{ 0 }; ///< 창의 왼쪽 아래 페이지 번호
            int32   _originY{ 0 };
        };

        static uint64 makeKey( uint32 level, int32 pageX, int32 pageY );
        /** @brief 빛 축 · 깊이 구간을 맞춥니다. 달라졌으면 캐시를 버립니다. 축을 얻지 못하면 false 입니다. */
        [[nodiscard]] bool updateLightSpace( const VirtualShadowInput& input );
        void               collectRequests( const VirtualShadowInput& input );
        /** @brief 깊이 타일이 덮는 창 안 페이지를 `_arrVisible` 에 적습니다(가장 거친 레벨은 적지 않는다). */
        void markVisiblePages( const OcclusionTileSnapshot& snapshot );
        /** @brief 요청 목록에서 가려진 고운 페이지를 빼고, 풀에 넘치면 고운 레벨을 뺍니다. */
        void filterRequests( const VirtualShadowInput& input );
        void allocatePages();
        /** @brief 빈 칸, 없으면 이번 프레임에 쓰지 않은 가장 오래된 칸입니다. 없으면 `kPoolSlotCount` 입니다. */
        uint32   findFreeSlot() const;
        float4x4 makeRectViewProj( float32 minX, float32 minY, float32 maxX, float32 maxY ) const;

    private:
        array<PoolSlot, kPoolSlotCount> _arrSlot;
        unordered_map<uint64, uint32>   _mapSlot; ///< 페이지 키 → 풀 칸
        array<Level, kLevelCount>       _arrLevel;
        vector<PageRequest>             _listRequest;
        vector<VirtualShadowPageDraw>   _listPageDraw;
        array<uint8, kTableEntryCount>  _arrVisible; ///< 표 차례(레벨, y, x)마다 깊이 타일이 덮었는지
        uint32                          _resolutionBias;
        float3                          _lightRight;
        float3                          _lightUp;
        float3                          _lightDirection;
        uint64                          _staticGeneration;
        uint64                          _frameIndex;
        float32                         _shadowDistance;
        float32                         _depthNear; ///< 빛 방향 좌표의 그림자 깊이 구간
        float32                         _depthFar;
        uint8                           _bActive;
    };
} // namespace sw
