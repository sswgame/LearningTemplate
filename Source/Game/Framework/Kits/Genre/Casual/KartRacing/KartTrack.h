/**
 * @file KartTrack.h
 * @brief 카트 트랙을 정의합니다. 닫힌 중심선(`SplinePath` 의 호 길이 표), 폭, 체크포인트 문(지름길 방지), 아이템 상자, 부스트 패드, 표면 구간(오프로드 · 빙판 · 눈)과 XML 카탈로그를 다룹니다.
 * @details 좌표는 기반 `KinematicVehicleMotor` 와 같다. +Y 가 위이고, 요 0 이 +Z 이며, 오른쪽은 (tz, 0, -tx) 이다. 트랙 위의 위치는 "중심선 거리(0..길이) + 옆 비킴(오른쪽 +)" 으로 나타낸다.
 *          트랙은 `IVehicleGround` 이므로 차가 그대로 밟는다. 높이는 중심선 높이이고, 폭 밖은 속도 배율이 1 보다 작으며 표면 구간이 속도 배율 · 구름 저항 · 그립을 바꾼다.
 *          결승선은 거리 0 이고 체크포인트는 그 사이의 거리이다. 문은 중심선에 직각인 선분이므로, 안쪽 풀밭을 가로지르는 지름길은 문을 지나지 않는다.
 *          곡선은 무버 · 카메라 레일 · 강 · 길 메시와 같은 `SplinePath` 하나다. 거리 · 투영 · 표본은 그 호 길이 표의 꺾은선 위에서 구한다.
 *          표본과 투영이 같은 꺾은선을 봐야 표본 자리를 다시 투영했을 때 옆 비킴이 0 이다(곡선 위 점이면 현의 처짐만큼 어긋난다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Movement/KinematicVehicleMotor.h"
#include "Game/Framework/Runtime/World/Spline/SplinePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct SplineRoadShape;

    /** @brief `<Point x="0" y="0" z="100"/>` — 길 중심선의 조절점 하나입니다(y 는 적지 않으면 0). */
    REFLECT()
    struct KartTrackPointDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY( Required )
        float32 _z{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief `<Checkpoint at="0.5"/>` — 체크포인트 하나입니다(비율 0..1). */
    REFLECT()
    struct KartCheckpointDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _at{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템 상자의 위치입니다. `_at` 은 한 바퀴에 대한 비율(0..1)입니다. */
    REFLECT()
    struct KartItemBoxDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _at{ 0.0f };
        PROPERTY()
        float32 _offset{ 0.0f }; ///< 옆 비킴이다(m, 오른쪽이 +)
    };
} // namespace sw

namespace sw
{
    /** @brief 부스트 패드입니다. 중심선 거리 `_at` 을 가운데로 하고 길이 `_length`, 폭 `_width` 인 사각형입니다. */
    REFLECT()
    struct KartBoostPadDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _at{ 0.0f };
        PROPERTY()
        float32 _offset{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _length{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _width{ 4.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{ Duration::fromSeconds( 1 ) }; ///< 부스트 시간
        PROPERTY( Min = 0.0, Tooltip = "Upward speed given by a glide pad (m/s, 0 is a plain boost pad)" )
        float32 _launchSpeed{ 0.0f };
        PROPERTY( Min = 0.1, Tooltip = "Fall gravity while gliding from this pad (m/s^2)" )
        float32 _glideGravity{ 8.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 표면 구간의 종류입니다. XML 에는 열거자 이름 그대로 적습니다. */
    ENUM()
    enum class KartZoneKind : uint8
    {
        Surface = 0, ///< 바닥 성질만 바꾼다(모래 · 빙판 · 눈)
        AntiGravity, ///< 차가 바닥에서 뜨고, 서로 부딪히면 둘 다 가속한다
        Water,       ///< 수중 — 낙하가 느리다
    };

    /**
     * @brief 표면 구간입니다. 거리 `_from`..`_to`(비율이며 결승선을 넘어 감겨도 됩니다)와 옆 비킴 범위 안의 표면(속도 배율 · 구름 저항 · 그립 배율 · 낙하 중력 배율)을 정합니다.
     * @details 모래 · 잔디 · 물웅덩이(속도 배율), 빙판(낮은 구름 저항 · 그립), 눈(높은 구름 저항)이 같은 원소다. 겹치면 속도 배율 · 그립 · 중력 배율은 작은 쪽, 구름 저항은 뒤의 구간이 이긴다.
     */
    REFLECT()
    struct KartSurfaceZoneDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _from{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _to{ 0.0f };
        /** @brief 길 구간(`SplineRoadSection::_id`)입니다. 적으면 거리 범위는 씬 길의 그 구간이고 `_from` · `_to` 는 적지 않는다(그린 길과 같은 값을 한 곳에만 둔다). */
        PROPERTY( Tooltip = "Road section id on the scene road; the zone then takes its span from there instead of from/to" )
        hashed_string _section{};
        PROPERTY()
        float32 _minOffset{ -1000.0f };
        PROPERTY( Min = "_minOffset" )
        float32 _maxOffset{ 1000.0f };
        PROPERTY( Name = "scale", Min = 0.0 )
        float32 _speedScale{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Rolling resistance coefficient in the zone (ice low, sand and snow high)" )
        float32 _rollingResistance{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Side grip scale in the zone (ice below 1)" )
        float32 _gripScale{ 1.0f };
        PROPERTY( Name = "kind", Tooltip = "Surface, AntiGravity or Water" )
        KartZoneKind _kind{ KartZoneKind::Surface };
        PROPERTY( Name = "gravity", Min = 0.05, Tooltip = "Fall gravity scale in the zone (water below 1)" )
        float32 _gravityScale{ 1.0f };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "Boost both karts get when they touch inside an anti-gravity zone (0 = none)" )
        Duration _spinBoost{ Duration::zero() };
    };
} // namespace sw

namespace sw
{
    /** @brief 코인 하나입니다. 중심선 비율 `_at`, 옆 거리 `_offset` 에 놓입니다. */
    REFLECT()
    struct KartCoinDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _at{ 0.0f };
        PROPERTY()
        float32 _offset{ 0.0f };
    };

    /** @brief 트랙 정의 하나입니다(XML 의 `<Track>` 하나에 해당합니다). */
    REFLECT()
    struct KartTrackDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string                  _name{};
        vector<float3>          _listControlPoint{}; ///< 닫힌 Catmull-Rom 의 조절점이다(3개 이상, 진행 순서). 씬 스플라인을 중심선으로 쓰는 트랙은 비운다
        vector<float32>         _listCheckpoint{};   ///< 체크포인트 위치이다(비율 0..1이며 오름차순으로 정리된다)
        vector<KartItemBoxDef>  _listItemBox{};
        vector<KartBoostPadDef> _listBoostPad{};
        vector<KartCoinDef>     _listCoin{};
        PROPERTY( Min = 0.0, Tooltip = "Reach of a coin (m)" )
        float32 _coinReach{ 1.5f };
        PROPERTY( Min = 0.0, Tooltip = "Top speed added by each coin, as a fraction" )
        float32 _coinSpeedBonus{ 0.02f };
        PROPERTY( Min = 0, Tooltip = "Most coins that still add speed" )
        int32                      _coinLimit{ 10 };
        vector<KartSurfaceZoneDef> _listSurfaceZone{};
        PROPERTY( Min = 0.1 )
        float32 _width{ 12.0f }; ///< 길 폭(m)이다. 밖은 오프로드이다
        PROPERTY( Min = 0.0 )
        float32 _offroadScale{ 0.5f }; ///< 길 밖의 속도 배율
        PROPERTY( Min = 0.0 )
        float32 _rollingResistance{ 0.0f }; ///< 구간 밖 길의 구름 저항 계수(0 이면 경사 중력과 공기 저항만 남는다)
        PROPERTY( Min = 0.0 )
        float32 _gateMargin{ 6.0f }; ///< 문이 길 가장자리 밖으로 더 뻗는 길이(m)이다. 길을 살짝 벗어나도 지나간 것으로 본다
        PROPERTY( Name = "laps", Min = 1 )
        int32 _lapCount{ 3 };
        PROPERTY( Name = "samples", Min = 1 )
        int32 _samplesPerSegment{ 16 }; ///< 조절점 사이의 샘플 수
        /** @brief 이어진 긴 코스의 녹아웃 투어입니다 — 탈락을 바퀴가 아니라 체크포인트마다 정하고, 출발할 때부터 켜져 있습니다. */
        PROPERTY( Name = "checkpointKnockout" )
        bool _bCheckpointKnockout{ false };

        /**
         * @brief 씬 길 @p pRoad 의 값을 싣습니다. 길이 있으면 폭은 길 단면 폭이고, 길 구간을 적은 표면 구간(`KartSurfaceZoneDef::_section`)은 거리 범위를 그 구간에서 읽습니다.
         * @details 그린 길과 달리는 길을 한 곳(길)에서 정한다. 길이 없으면(nullptr) 폭은 그대로다.
         * @return 구간을 적은 표면 구간이 있는데 길이 없거나 길에 그 구간이 없으면 오류를 남기고 false 입니다(폴백 없음).
         */
        [[nodiscard]] bool applyRoad( const SplineRoadShape* pRoad );
    };
} // namespace sw

namespace sw
{
    /** @brief 중심선 위로 내린 투영 결과입니다. */
    struct KartTrackProjection
    {
        float3  _position{}; ///< 중심선 위에서 가장 가까운 점
        float3  _tangent{ 0.0f, 0.0f, 1.0f };
        float32 _distance{ 0.0f }; ///< 결승선부터의 중심선 거리(0..길이)
        float32 _offset{ 0.0f };   ///< 옆 비킴(오른쪽이 +)
        int32   _segment{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 중심선 위 한 지점의 좌표계입니다. */
    struct KartTrackFrame
    {
        float3 _position{};
        float3 _tangent{ 0.0f, 0.0f, 1.0f }; ///< 수평 단위 접선
        float3 _right{ 1.0f, 0.0f, 0.0f };   ///< 수평 단위 벡터이며 오른쪽을 가리킨다

        /** @brief 중심선에서 오른쪽으로 @p offset 만큼 비킨 자리입니다(음수는 왼쪽). 높이는 중심선 그대로다. */
        float3 makePoint( float32 offset ) const { return float3{ _position._x + _right._x * offset, _position._y, _position._z + _right._z * offset }; }
    };
} // namespace sw

namespace sw
{
    /** @brief 문 하나입니다. 중심선에 직각인 선분이며, 0번은 결승선이고 1번부터는 체크포인트입니다. */
    struct KartTrackGate
    {
        float3  _left{};
        float3  _right{};
        float3  _forward{ 0.0f, 0.0f, 1.0f };
        float32 _distance{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 부스트 패드와 오프로드 구간을 거리(m)로 바꾼 것입니다. */
    struct KartBoostPad
    {
        KartBoostPadDef _def{};
        float32         _distance{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @class KartTrack
     * @brief 중심선(`SplinePath`)과 정의로 거리, 투영, 문 통과를 계산합니다. 차의 땅(`IVehicleGround`)이기도 합니다.
     */
    class SW_KIT_API KartTrack final : public IVehicleGround
    {
    public:
        KartTrack();

        /** @brief 정의의 조절점으로 닫힌 Catmull-Rom 중심선을 만듭니다. 조절점이 3개보다 적거나 폭이 0 이하이거나 길이가 0 이면 false 를 반환하고 비어 있는 상태가 됩니다. */
        [[nodiscard]] bool initialize( const KartTrackDef& def );
        /**
         * @brief 씬의 스플라인(`SplineComponent::getWorldPath`)을 중심선으로 씁니다. 정의의 조절점은 읽지 않습니다.
         * @return 곡선이 닫혀 있지 않거나 비었거나 폭이 0 이하이거나 길이가 0 이면 false 이고 비어 있는 상태가 됩니다.
         */
        [[nodiscard]] bool initialize( const KartTrackDef& def, const SplinePath& spline );

        /** @brief 가장 가까운 중심선 위치를 반환합니다(모든 구간을 검사합니다). */
        KartTrackProjection project( const float3& position ) const;
        /** @brief @p hintDistance 앞뒤 @p searchRange(m) 안의 구간만 검사합니다(겹쳐 지나는 트랙이나 질의가 많을 때 씁니다). */
        KartTrackProjection project( const float3& position, float32 hintDistance, float32 searchRange ) const;
        /** @brief 거리 @p distance 의 좌표계를 반환합니다(감긴 거리도 허용합니다). */
        KartTrackFrame sample( float32 distance ) const;
        /** @brief 거리를 [0, 길이) 로 감습니다. */
        float32 wrapDistance( float32 distance ) const;
        /** @brief @p fromDistance 에서 @p toDistance 로 앞으로 간 거리를 (-길이/2, 길이/2] 범위로 반환합니다. */
        float32 computeSignedGap( float32 fromDistance, float32 toDistance ) const;
        /** @brief @p distance 에서 @p ahead(m) 앞까지 진행 방향이 도는 각(라디안, 오른쪽이 +)을 반환합니다. AI 가 곡선을 읽을 때 씁니다. */
        float32 computeHeadingChange( float32 distance, float32 ahead ) const;
        /** @brief 이동 @p from 에서 @p to 가 문 @p gateIndex 를 지났으면 방향(1 은 앞, -1 은 뒤)을 반환하고, 아니면 0 을 반환합니다. 수평으로만 봅니다. */
        int32 computeGateCrossing( int32 gateIndex, const float3& from, const float3& to ) const;
        /** @brief 그 위치의 부스트 패드 번호를 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findBoostPadAt( const float3& position ) const;
        /**
         * @brief 부스트 패드 규칙입니다. 땅에 붙은 차가 패드에 새로 올라서면 부스트를 겁니다(같은 패드 위에 있는 동안은 한 번만 겁니다).
         * @details 경기와 고스트 재생이 이 함수를 같은 순서(차 걸음 다음)로 호출하므로 경로가 같아진다. 부스트를 걸었으면 true 를 반환한다.
         */
        [[nodiscard]] bool applyBoostPad( KinematicVehicleMotor& motor, int32& inoutLastPad ) const;
        /** @brief 길 폭 안에 있는지 반환합니다. */
        bool isOnRoad( const float3& position ) const;

        float32        sampleHeight( float32 x, float32 z ) const override;
        VehicleSurface sampleSurface( float32 x, float32 z ) const override;
        /** @brief @p position 을 덮는 @p kind 구간입니다. 없으면 nullptr 입니다. */
        const KartSurfaceZoneDef* findZoneAt( const float3& position, KartZoneKind kind ) const;

        bool                  isValid() const { return _spline.isValid(); }
        float32               getLength() const { return _spline.getLength(); }
        float32               getWidth() const { return _def._width; }
        int32                 getLapCount() const { return _def._lapCount; }
        const vector<float3>& getCoinPositions() const { return _listCoinPosition; }
        /**
         * @brief @p position 이 새 코인에 닿았으면 수를 올리고 최고 속도 배율을 반환합니다. 코인은 차마다 지나갈 때 한 번 줍고, 다른 코인을 줍기 전에는 다시 주지 않습니다.
         * @details 경기와 고스트 재생이 같은 함수를 지나 같은 속도를 냅니다.
         */
        optional<float32> collectCoin( const float3& position, int32& inoutLastCoin, int32& inoutCoinCount ) const;
        /** @brief 체크포인트 수를 반환합니다(결승선은 뺍니다). */
        int32                 getCheckpointCount() const { return static_cast<int32>( _listGate.size() ) - 1; }
        const KartTrackGate&  getGate( int32 gateIndex ) const { return _listGate[static_cast<size_t>( gateIndex )]; }
        const vector<float3>& getItemBoxPositions() const { return _listItemBoxPosition; }
        /** @brief 중심선입니다. 길 모습은 호 길이 표(`SplinePath::getTablePoints`)의 꺾은선을 그린다. */
        const SplinePath&   getSpline() const { return _spline; }
        const KartTrackDef& getDef() const { return _def; }
        /** @brief 길을 (다시) 세울 때마다 새로 받는 토큰입니다. 길에서 만든 보기 목록을 든 쪽이 토큰을 들고 견주어 다시 만들지 정한다(복사한 길은 같은 길이라 같은 토큰). */
        const IdentityToken& getRevision() const { return _revision; }

    private:
        /** @brief `_spline` 을 세운 뒤의 공통 처리(길이 검사, 문, 아이템 상자, 부스트 패드)입니다. */
        [[nodiscard]] bool rebuildFromSpline();
        KartTrackGate      makeGate( float32 distance ) const;
        /** @brief @p distance 가 [@p fromDistance, @p toDistance] 안에 있는지 반환합니다(감김을 허용합니다). */
        bool isWithinSpan( float32 distance, float32 fromDistance, float32 toDistance ) const;
        bool isInZone( const KartSurfaceZoneDef& zone, const KartTrackProjection& projection ) const;

    private:
        KartTrackDef          _def;
        SplinePath            _spline;
        vector<KartTrackGate> _listGate;
        vector<float3>        _listItemBoxPosition;
        vector<float3>        _listCoinPosition;
        vector<KartBoostPad>  _listBoostPad;
        IdentityToken         _revision;
    };
} // namespace sw

namespace sw
{
    /**
     * @class KartTrackCatalog
     * @brief `<KartTrackCatalog><Track id="ring" name="Ring" width="12" laps="3" offroadScale="0.5" samples="16"><Point x="0" y="0" z="0"/>...
     *        <Checkpoint at="0.33"/><ItemBox at="0.5" offset="-3"/><BoostPad at="0.2" offset="0" length="4" width="4" duration="1"/>
     *        <Surface from="0.6" to="0.65" minOffset="-6" maxOffset="0" scale="0.4" rollingResistance="0.1" gripScale="1"/></Track></KartTrackCatalog>` 를 읽습니다.
     * @details 점이 하나나 둘인 트랙은 오류를 남기고 건너뛴다. 점이 없는 트랙은 씬의 스플라인을 중심선으로 쓴다. 같은 id 가 둘이면 뒤의 것이 이긴다.
     */
    class SW_KIT_API KartTrackCatalog : public GameCatalog<KartTrackDef, XMLCatalog<KartTrackCatalog>>
    {
        friend class XMLCatalog<KartTrackCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.karttracks.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "KartTrackCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<KartTrackCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".karttracks.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `KartTrack.cpp` 의 줄이 로더를 더한다). 팩의 `*.karttracks.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

    private:
        static constexpr const utf8* kXMLRootName = "KartTrackCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Track>` 하나를 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadTrack( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<KartTrackCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, KartTrackCatalog );
} // namespace sw
