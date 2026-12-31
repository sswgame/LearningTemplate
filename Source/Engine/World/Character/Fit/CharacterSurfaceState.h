/**
 * @file CharacterSurfaceState.h
 * @brief 몸 표면 상태입니다. 몸 영역마다 머티리얼 값 채널(젖음, 흙, 피, 상처 등)과, 부품마다 UV 공간 마스크(맞은 위치 스탬프, 찢김 구멍)를 담습니다.
 * @details 채널은 데이터 테이블(`SurfaceChannelTable`, `*.surfacechannels.xml`)의 항목 하나씩이며, 이름, 초당 감쇠, 최댓값, UV 마스크 해상도,
 *          알파 잘라 내기(찢김)를 가진다. 영역 값은 머티리얼 파라미터로 올리고(영역마다 채널 순서의 벡터), UV 마스크는 텍스처로 올린다(통합 쪽 일이다).
 *          찢김 채널은 머티리얼이 알파로 잘라 구멍을 내고, 다 찢긴 삼각형은 잘라 내기와 같은 보임 마스크 경로(`FitPartResult::hideTriangles`)로
 *          조립된 메시에서 뺀다.
 *
 *          XML 예:
 *          @code
 *          <SurfaceChannels>
 *            <Channel name="Wet" decayPerSecond="0.05"/>
 *            <Channel name="Blood" decayPerSecond="0.01" washPerSecond="0.2" maskResolution="64"/>
 *            <Channel name="Tear" maskResolution="128" clip="true"/>
 *          </SurfaceChannels>
 *          @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AppearanceGeometry;

    class CharacterDataReader;
    class XMLNode;

    /** @brief 표면 채널 하나입니다. 마스크 해상도가 0 이면 영역 값만 있고 UV 마스크가 없습니다. */
    REFLECT()
    struct SW_API SurfaceChannelDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Min = 0.0 )
        float32 _decayPerSecond{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Extra decay per second while the body is under water, scaled by how deep it is (0 = water does not wash this channel: wounds, tears)" )
        float32 _washPerSecond{ 0.0f }; ///< 물이 씻는 빠르기(초당, 완전히 잠겼을 때) — 흙 · 피만 쓰고 상처 · 찢김은 0 으로 보존한다
        PROPERTY( Name = "max", Min = 0.0001 )
        float32 _maxValue{ 1.0f };
        PROPERTY( Max = 4096 )
        uint16 _maskResolution{ 0 };
        PROPERTY( Max = 7, Tooltip = "Slot of this channel in the two packed RGBA mask textures (0..3 first, 4..7 second). Only read when the channel has a mask; the shader decides the slot meaning" )
        uint8 _maskSlot{ 0 };
        PROPERTY()
        uint8 _bClip : 1; ///< 머티리얼이 알파로 잘라 구멍을 낸다(찢김)

        /** @brief 마스크 텍스처 한 장(RGBA)에 담는 채널 수와 부품마다의 텍스처 수입니다. 셰이더(surface_channels.hlsli)의 칸 뜻과 짝이다. */
        static constexpr uint32 kMaskSlotsPerTexture = 4;
        static constexpr uint32 kMaskTextureCount    = 2;

        SurfaceChannelDef();
    };

    /** @brief 표면 채널 표입니다. 파일에서 읽는 길은 공유 캐시 하나다(`SharedAssetCache<SurfaceChannelTable>::load`). */
    REFLECT( DevReflect )
    class SW_API SurfaceChannelTable
    {
        friend struct AssetTypeLoader;

    public:
        REFLECT_BODY( DevReflect );
        /** @brief 이 데이터 종류입니다(등록은 `CharacterSurfaceState.cpp` 의 캐시 등록 줄이 로더를 더한다). 타입 있는 참조 `AssetRef<SurfaceChannelTable>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "surfacechannels", AssetTypeDesc::PathRule{ {}, {}, ".surfacechannels.xml" }, {} );

        /** @brief 채널들입니다. */
        const vector<SurfaceChannelDef>& getChannels() const { return _listChannel; }

    private:
        /** @brief 에셋 파일에서 읽습니다. 종류의 로더(공유 캐시)만 부른다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        FUNCTION( TestCallable )
        void readRoot( const XMLNode& root, CharacterDataReader& reader );
        /** @brief 이름의 채널 번호입니다. 없으면 없음입니다. */
        optional<uint32> findChannelIndex( const hashed_string& name ) const;

    private:
        vector<SurfaceChannelDef> _listChannel;
    };

    /**
     * @brief 표면 채널 표를 경로마다 한 벌 나눠 줍니다("surfacechannels", 인스턴스화는 `CharacterSurfaceState.cpp`). 다시 읽으면 새 판을 넣습니다(멤버로 쥐는 쪽은 `SharedAssetRef` 로 새 판을 본다).
     * @details 캐릭터마다 엔진 기본 채널 표를 다시 읽지 않는다. 표면 상태(`CharacterSurfaceState`)는 만들 때 표를 복사해 든다(영역 × 채널 값의 배치가 표 순서다).
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, SurfaceChannelTable );

    /**
     * @brief UV 공간 정사각 마스크(값 0..최댓값)입니다. 스탬프, 샘플링, 감쇠를 지원합니다.
     * @details 감쇠는 모든 셀에 같은 양이라 셀을 훑지 않고 누적 감쇠 하나만 올린다. 셀에는 칠한 때의 누적 감쇠를 더한 값을 두고, 읽을 때 뺀다.
     */
    class SW_API SurfaceMask
    {
    public:
        SurfaceMask();

        /** @brief 해상도 × 해상도 마스크를 모두 0 으로 둡니다. 셀 메모리는 처음 칠할 때 잡습니다. @p maxValue 는 텍스처에서 255 가 되는 값입니다(감쇠가 번호를 올리는 단위를 정한다). */
        void initialize( uint16 resolution, float32 maxValue );
        /**
         * @brief UV 원(@p uvCenter, 반지름 @p uvRadius, UV 단위) 안의 셀을 @p value 이상으로 올립니다(큰 쪽을 남깁니다). 가장자리 한 셀 폭은 부드럽게 처리합니다.
         * @return 바뀐 셀 수를 반환합니다.
         */
        uint32 paintCircle( const float2& uvCenter, float32 uvRadius, float32 value );
        /** @brief UV 위치의 값을 반환합니다(가장 가까운 셀이며, UV 는 [0, 1] 로 제한합니다). */
        float32 sample( const float2& uv ) const;
        /** @brief 모든 셀에서 @p amount 를 뺍니다(0 아래는 0 입니다). */
        void decay( float32 amount );
        /** @brief 해상도입니다. 0 이면 마스크가 없습니다. */
        uint16 getResolution() const { return _resolution; }
        /** @brief 셀 @p index(행 우선, v 가 행)의 값입니다. 메모리를 잡지 않은 마스크는 모든 셀이 0 입니다. */
        float32 getTexel( size_t index ) const
        {
            const float32 painted = _listTexel.empty() ? 0.0f : _listTexel[index] - _decayed;
            return painted > 0.0f ? painted : 0.0f;
        }
        /** @brief 잡아 둔 셀 수입니다. 칠한 적이 없거나 다 말랐으면 0 이고 모든 셀이 0 입니다. */
        size_t getTexelCount() const { return _listTexel.size(); }
        /** @brief `initialize` 뒤 칠한 셀을 모두 품는 사각형의 시작(포함)입니다. 마르거나 비워도 줄지 않아, 이 사각형만 다시 올리면 텍스처가 맞습니다. */
        const int2& getPaintedMin() const { return _paintedMin; }
        /** @brief 그 사각형의 끝(제외)입니다. 칠한 적이 없으면 (0, 0) 입니다. */
        const int2& getPaintedMax() const { return _paintedMax; }
        /** @brief 8 비트 텍스처에 드러날 만큼 셀 값이 바뀔 때마다 오르는 번호입니다(스탬프가 셀을 올렸거나, 감쇠가 최댓값의 1/255 만큼 쌓였거나, 다 말랐을 때). 텍스처로 다시 올릴지 이 값으로 가른다. */
        uint32 getRevision() const { return _revision; }
        /** @brief 셀 값의 상한(칠한 값의 최댓값에서 감쇠만큼 내려간 값)입니다. 0 이면 모든 셀이 0 입니다. */
        float32 getPeakValue() const { return _peakValue; }
        /** @brief 값이 @p threshold 이상인 셀의 비율(0..1)입니다. 찢긴 면적 상한이 이것으로 가른다. */
        float32 computeCoverage( float32 threshold ) const;

    private:
        static constexpr float32 kTriangleCornerCount = 3.0f; ///< 무게중심은 세 꼭짓점의 평균이다

    private:
        vector<float32> _listTexel; ///< 셀 값 + 칠한 때의 `_decayed`
        int2            _paintedMin;
        int2            _paintedMax;
        uint32          _revision;
        float32         _peakValue;       ///< 셀 값의 상한. 0 이면 모든 셀이 0 이다
        float32         _decayed;         ///< 셀을 잡은 뒤 쌓인 감쇠
        float32         _revisionDecayed; ///< `_revision` 을 마지막으로 올린 때의 `_decayed`
        float32         _visibleStep;     ///< 8 비트 텍스처의 한 단계에 드는 값
        uint16          _resolution;
    };

    /** @brief 캐릭터 하나의 표면 상태입니다. 영역 × 채널 값과 부품 × 마스크 채널의 UV 마스크를 담습니다. */
    class SW_API CharacterSurfaceState
    {
    public:
        /** @brief 채널 테이블, 영역 수, 부품 수로 상태를 만듭니다(모두 0). 테이블은 복사해 둡니다. */
        void initialize( const SurfaceChannelTable& channels, uint32 regionCount, uint32 partCount );

        /** @brief 영역의 채널 값을 정합니다(0..최댓값으로 제한합니다). 모르는 채널이나 영역이면 false 를 반환합니다. */
        bool setRegionValue( uint32 region, const hashed_string& channel, float32 value );
        /** @brief 모든 영역의 채널 값에 더합니다(채널은 한 번만 찾는다). 모르는 채널이면 false 를 반환합니다. */
        bool addAllRegionsValue( const hashed_string& channel, float32 amount );
        /** @brief 영역의 채널 값입니다. 모르면 0 입니다. */
        float32 getRegionValue( uint32 region, const hashed_string& channel ) const;
        /** @brief 영역의 머티리얼 파라미터(채널 순서의 값들)를 채웁니다(비우고 채움). */
        void getRegionParameters( uint32 region, vector<float32>& outListValue ) const;

        /**
         * @brief 맞은 위치에 스탬프를 찍습니다. 부품의 그 채널 UV 마스크에 원을 찍고, 영역 값도 @p value 만큼 올립니다(영역이 `kNoGroup` 이면 영역은 건너뜁니다).
         * @return 모르는 채널이나 부품이면 false 를 반환합니다. 마스크가 없는 채널은 영역 값만 올립니다.
         */
        bool paintHit( uint32 part, uint16 region, const hashed_string& channel, const float2& uvCenter, float32 uvRadius, float32 value );
        /** @brief 부품의 채널 마스크입니다. 없으면 nullptr 입니다. */
        const SurfaceMask* findMask( uint32 part, const hashed_string& channel ) const;

        /** @brief 시간을 흘립니다. 채널마다 초당 감쇠만큼 영역 값과 마스크를 내립니다(감쇠가 0 인 채널, 즉 찢김은 그대로 둡니다). */
        void update( float32 deltaSeconds );
        /** @brief 모든 영역 값과 마스크를 0 으로 돌립니다(채널 · 영역 · 부품 수는 그대로). 바뀐 것이 있으면 번호가 올라 머티리얼로 다시 올라간다. 풀 반환이 부릅니다. */
        void clear();
        /**
         * @brief 물이 씻습니다. 씻김 빠르기(`_washPerSecond`)가 있는 채널만 @p deltaSeconds × @p submersion(0..1, 잠긴 비율)만큼 영역 값과 마스크를 더 내립니다.
         * @details 씻김이 0 인 채널(젖음 · 상처 · 찢김)은 건드리지 않는다 — 물에 들어갔다고 모든 표시를 지우지 않는다. 젖음을 올리는 일은 부르는 쪽(`CharacterWetnessComponent`)이다.
         */
        void applyWater( float32 deltaSeconds, float32 submersion );
        /** @brief 채널의 모든 영역 값과 모든 부품 마스크 가운데 가장 큰 값입니다(머티리얼 스칼라 `_surface<채널>` 과 같은 값). 모르는 채널이면 0 입니다. */
        float32 computeMaxValue( const hashed_string& channel ) const;
        /** @brief 채널의 영역 값 가운데 가장 작은 값입니다 — 몸 전체에 걸린 몫이라 마스크 텍스처의 바닥값이 된다(영역 하나만 올린 값은 0 이다). */
        float32 computeFloorValue( const hashed_string& channel ) const;
        /** @brief 영역 값이나 마스크 번호(`SurfaceMask::getRevision`)가 바뀔 때마다 오르는 번호입니다. 머티리얼에 다시 올릴지 이 값으로 가른다(바뀐 것이 없는 프레임은 올리지 않는다). */
        uint64 getRevision() const { return _revision; }
        /** @brief 채널 정의입니다(순서는 `getRegionParameters` 의 값 순서와 같다). */
        const vector<SurfaceChannelDef>& getChannels() const { return _listChannel; }
        /** @brief 영역 수입니다. */
        uint32 getRegionCount() const { return _regionCount; }
        /** @brief 부품 수입니다. */
        uint32 getPartCount() const { return _partCount; }

    private:
        /** @brief 채널 @p channel 의 번호입니다. 없으면 빈 값입니다. */
        optional<size_t> findChannelIndex( const hashed_string& channel ) const;
        /** @brief 이미 찾은 채널 번호의 영역 값에 더하고 0..최댓값으로 자릅니다(바뀌면 번호를 올린다). */
        void addToSlot( uint32 region, size_t channelIndex, float32 amount );
        /** @brief 채널마다 빠르기 칸 @p pRatePerSecond × @p seconds 만큼 영역 값과 마스크를 내립니다(감쇠 · 씻김). */
        void decayChannels( float32 seconds, float32 SurfaceChannelDef::* pRatePerSecond );
        /** @brief 영역의 채널 값에 더합니다. 모르는 채널이나 영역이면 false 를 반환합니다. */
        bool addRegionValue( uint32 region, const hashed_string& channel, float32 amount );

    private:
        vector<SurfaceChannelDef> _listChannel;
        vector<float32>           _listRegionValue; /**< 영역 × 채널(행 = 영역) */
        vector<SurfaceMask>       _listMask;        /**< 부품 × 채널 마스크다(행은 부품). 마스크가 없는 채널은 해상도가 0 이다. */
        uint32                    _regionCount{ 0 };
        uint32                    _partCount{ 0 };
        uint64                    _revision{ 0 };
    };
} // namespace sw
