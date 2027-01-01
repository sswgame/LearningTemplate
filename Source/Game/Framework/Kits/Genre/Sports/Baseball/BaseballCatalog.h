/**
 * @file BaseballCatalog.h
 * @brief 야구 3이닝 한 판의 데이터(`*.baseball.xml`)입니다. 규칙 · 구장 · 공 · 구종 · 투구 · 타격 · 수비 · 주루 · 봇 난이도를 읽습니다.
 * @details 수치는 모두 `Required` 다. 빠진 칸을 코드의 기본값으로 메우지 않는다. 거리는 m, 시간은 초이고 홈 베이스가 원점, 2루는 +Z, 1루는 +X 쪽이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Rules>` — 이닝 · 볼카운트와 죽은 공의 시간입니다. */
    REFLECT()
    struct BaseballRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _inningCount{ 0 };
        PROPERTY( Required, Min = 0 )
        int32 _overtimeInningCount{ 0 }; ///< 동점이면 더 하는 이닝. 그래도 같으면 무승부다
        PROPERTY( Required, Min = 1 )
        int32 _ballLimit{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _strikeLimit{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _outLimit{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _leadLimit{ 0 }; ///< 두 팀이 같은 수의 이닝을 공격한 뒤 이만큼 벌어졌으면 끝난다(콜드). 말 공격이 앞서면 그 자리에서다
        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _pitchClock{}; ///< 이 안에 던지지 않으면 가운데로 저절로 던진다
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _deadBallTime{}; ///< 다음 투구를 고르기까지
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _sideChangeTime{}; ///< 공수가 바뀔 때는 이만큼이다
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _quietTime{}; ///< 수비가 공을 쥐고 뛰는 주자가 없는 채 이만큼 지나면 플레이가 끝난다
    };

    /** @brief 수비가 투구를 기다리는 자리 하나입니다. */
    REFLECT()
    struct BaseballSpotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float2 _position{}; ///< 땅(XZ)
    };

    /** @brief `<Field>` — 구장의 도형입니다. 담장은 경계를 따라 서고, `<Spot>` 은 투수 · 포수가 앞의 둘이다. */
    REFLECT()
    struct SW_KIT_API BaseballFieldDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "Bounds" )
        FieldBounds _bounds{};
        PROPERTY( Required, Min = 1.0 )
        float32 _baseDistance{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _fenceHeight{ 0.0f };
        PROPERTY( Required, Min = 0.05 )
        float32 _fenceThickness{ 0.0f };
        PROPERTY( Name = "GroundSurface" )
        BallSurfaceDef _groundSurface{};
        PROPERTY( Name = "FenceSurface" )
        BallSurfaceDef _fenceSurface{};
        PROPERTY( XMLForm = Repeated, Name = "Spot" )
        vector<BaseballSpotDef> _listSpot{};

        /** @brief 홈에서 1 · 2 · 3루를 돌아 홈까지를 0 .. 4 로 잰 곳 @p run 의 땅 자리입니다. */
        float3 computeBasePoint( float32 run ) const;
        /** @brief 두 파울선 사이이면 true 입니다. */
        static bool isFair( const float3& position ) { return position._z >= ( position._x < 0.0f ? -position._x : position._x ); }
    };

    /** @brief `<Zone>` — 홈 베이스 위의 스트라이크 존입니다. */
    REFLECT()
    struct BaseballZoneDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.05 )
        float32 _halfWidth{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _minHeight{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _maxHeight{ 0.0f };

        float32 getHalfHeight() const { return ( _maxHeight - _minHeight ) * 0.5f; }
        float32 getMiddle() const { return ( _maxHeight + _minHeight ) * 0.5f; }
    };

    /** @brief `<Pitch id="…">` — 구종 하나입니다. 겨눈 자리에는 늘 닿고, 빠르기와 휘는 길이 다르다. */
    REFLECT()
    struct BaseballPitchDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Baseball pitch name", Meta = "Localizable" )
        string _name{};
        PROPERTY( Required, Min = 0.01 )
        float32 _apexClearance{ 0.0f }; ///< 손보다 이만큼 떠올랐다 떨어진다. 클수록 느린 공이다
        PROPERTY( Required )
        float3 _spin{}; ///< 라디안/초. 역회전은 +X, 옆으로 휘는 공은 Y 축이다
    };

    /** @brief `<Delivery>` — 투구 동작의 때와 제구입니다. 놓는 창의 `score` 는 흔들림에서 덜어 내는 백분율이다. */
    REFLECT()
    struct BaseballDeliveryDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _windupTime{}; ///< 누르기 시작해 놓기에 가장 좋은 때까지
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _maxHoldTime{}; ///< 이만큼 누르면 저절로 던진다
        PROPERTY( Name = "Release" )
        TimingJudge _release{};
        PROPERTY( Required )
        float3 _releasePoint{};
        PROPERTY( Required, Min = 0.1 )
        float32 _aimReach{ 0.0f }; ///< 이동 축을 끝까지 밀었을 때 겨누는 곳(존 절반의 배수). 1 을 넘으면 볼도 던질 수 있다
        PROPERTY( Required, Min = 0.0 )
        float32 _scatter{ 0.0f }; ///< 능력치 control 이 0 인 투수의 흔들림(m)
        PROPERTY( Required, Min = 0.0 )
        float32 _timingError{ 0.0f }; ///< 창을 벗어난 시간마다 더 흔들리는 거리(m/s)
        PROPERTY( Required, Min = 0.06 )
        float32 _minHeight{ 0.0f }; ///< 아무리 낮아도 홈 베이스 위 이 높이로 지난다
    };

    /**
     * @brief `<Swing>` — 타격입니다. 어긋난 때가 좌우를, 겨눈 높이가 발사각을 정한다.
     * @details 이르면 왼쪽(-X), 늦으면 오른쪽이다. 맞은 정도 = 창의 `score`(백분율) × (1 - 존 가운데에서 벗어난 정도 × `_edgeLoss`) 이고 타구 속력에 곱한다.
     */
    REFLECT()
    struct BaseballSwingDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.01, Units = s )
        Duration _swingTime{}; ///< 누르고 방망이가 홈 베이스에 닿기까지
        PROPERTY( Name = "Contact" )
        TimingJudge _contact{};
        PROPERTY( Required, Min = 0.0, Max = 0.9 )
        float32 _contactEase{ 0.0f }; ///< 능력치 contact 가 1 이면 어긋난 시간을 이 비율만큼 줄여 본다
        PROPERTY( Required, Min = 1.0 )
        float32 _yawPerSecond{ 0.0f }; ///< 1 초 어긋나면 돌아가는 각(도). 45 도를 넘으면 파울이다
        PROPERTY( Required )
        float32 _levelAngle{ 0.0f }; ///< 높이를 겨누지 않은 타구의 발사각(도)
        PROPERTY( Required, Min = 0.0 )
        float32 _aimAngle{ 0.0f }; ///< 위 · 아래로 끝까지 겨눌 때 더하고 빼는 각(도)
        PROPERTY( Required, Min = 0.0 )
        float32 _angleError{ 0.0f }; ///< contact 가 0 인 타자가 빗맞았을 때 흔들리는 각(도)
        PROPERTY( Required, Min = 1.0 )
        float32 _minSpeed{ 0.0f }; ///< 능력치 power 가 0 인 타자의 타구 속력
        PROPERTY( Required, Min = 1.0 )
        float32 _maxSpeed{ 0.0f }; ///< power 가 1 인 타자의 타구 속력
        PROPERTY( Required, Min = 0.0, Max = 0.5 )
        float32 _edgeLoss{ 0.0f }; ///< 존의 끝(가운데에서 1)에 온 공이 잃는 속력의 비율
        PROPERTY( Required, Min = 1.0 )
        float32 _reachRatio{ 0.0f }; ///< 존 절반의 이 배수보다 먼 공은 방망이가 닿지 않는다
        PROPERTY( Required, Min = 0.0 )
        float32 _spin{ 0.0f }; ///< 타구의 역회전(라디안/초)
    };

    /** @brief `<Fielding>` — 잡기 · 던지기 · 아웃의 수치입니다. */
    REFLECT()
    struct BaseballFieldingDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _catchRadius{ 0.0f };
        PROPERTY( Required, Min = 0.5 )
        float32 _reachHeight{ 0.0f }; ///< 뻗은 글러브의 높이
        PROPERTY( Required, Min = 0.1 )
        float32 _throwHeight{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _reactionTime{}; ///< 타구가 나간 뒤 수비가 움직이기까지
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _throwDelay{}; ///< 잡은 뒤 던지기까지
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _releaseLock{}; ///< 던진 선수(타구는 포수)가 그 공을 다시 잡지 못하는 시간
        PROPERTY( Required, Min = 1.0 )
        float32 _minThrowSpeed{ 0.0f }; ///< 능력치 arm 이 0 인 선수의 송구 속력
        PROPERTY( Required, Min = 1.0 )
        float32 _maxThrowSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.01 )
        float32 _minThrowApex{ 0.0f }; ///< 가까운 송구도 손보다 이만큼은 떠오른다
        PROPERTY( Required, Min = 0.1 )
        float32 _baseRadius{ 0.0f }; ///< 공을 든 수비가 베이스에서 이 안이면 밟은 것이다
        PROPERTY( Required, Min = 0.1 )
        float32 _tagRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _carryRange{ 0.0f }; ///< 베이스가 이보다 가까우면 던지지 않고 직접 밟으러 간다
        PROPERTY( Required, Min = 1.0 )
        float32 _relayDistance{ 0.0f }; ///< 홈에서 이보다 먼 곳에서 쥔 공은 잡을 주자가 없어도 2루로 돌린다
    };

    /** @brief `<Running>` — 달리기입니다. 최고 속력은 수비에도 쓴다. */
    REFLECT()
    struct BaseballRunningDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _minSpeed{ 0.0f }; ///< 능력치 speed 가 0 인 선수의 속력
        PROPERTY( Required, Min = 0.1 )
        float32 _maxSpeed{ 0.0f };
        PROPERTY( Required )
        float32 _safeMargin{ 0.0f }; ///< 공보다 이만큼(초) 먼저 닿을 것 같으면 저절로 다음 베이스로 뛴다
        PROPERTY( Required, Min = 1.0 )
        float32 _deadBallSpeed{ 0.0f }; ///< 죽은 공(홈런 · 볼넷 · 파울)에서 제 베이스로 가는 속력
    };

    /** @brief `<Bot id="…">` — 봇 난이도 하나입니다. */
    REFLECT()
    struct BaseballBotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _thinkInterval{}; ///< 수비 한 명이 할 일을 다시 정하는 간격. 선수마다 엇갈린다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _pitchDelay{}; ///< 투구를 고르는 데 걸리는 시간
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _releaseError{}; ///< 놓는 때가 어긋나는 폭(±)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _zoneChance{ 0.0f }; ///< 존 안을 겨눌 확률
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _swingError{}; ///< 휘두르는 때가 어긋나는 폭(±)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _swingChance{ 0.0f }; ///< 스트라이크에 휘두를 확률
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _chaseChance{ 0.0f }; ///< 볼에 휘두를 확률
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _aimSpread{ 0.0f }; ///< 타격에서 위 · 아래로 겨누는 폭
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _stealChance{ 0.0f }; ///< 투구 하나마다 도루를 걸 확률
        PROPERTY( Required )
        float32 _runMargin{ 0.0f }; ///< 공보다 이만큼(초) 먼저 닿을 것 같으면 한 베이스 더 뛰게 한다
    };

    /**
     * @class BaseballCatalog
     * @brief `<BaseballCatalog><Rules …/><Field …>…</Field><Zone …/><Ball …/><Body …/><Pitch …/><Delivery …>…</Delivery><Swing …>…</Swing><Fielding …/><Running …/><Bot …/></BaseballCatalog>` 를 읽습니다.
     */
    class SW_KIT_API BaseballCatalog : public XMLCatalog<BaseballCatalog>
    {
        friend class XMLCatalog<BaseballCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( baseball );

        static constexpr int32 kTeamSize = 9; ///< 한 팀의 선수 수. `<Spot>` 의 수와 같다

        BaseballCatalog();

        const BaseballRules&                 getRules() const { return _rules; }
        const BaseballFieldDef&              getField() const { return _field; }
        const BaseballZoneDef&               getZone() const { return _zone; }
        const BallDef&                       getBall() const { return _ball; }
        const FieldPlayerRules&              getBody() const { return _body; }
        const GameCatalog<BaseballPitchDef>& getPitches() const { return _pitchCatalog; }
        const BaseballDeliveryDef&           getDelivery() const { return _delivery; }
        const BaseballSwingDef&              getSwing() const { return _swing; }
        const BaseballFieldingDef&           getFielding() const { return _fielding; }
        const BaseballRunningDef&            getRunning() const { return _running; }
        const GameCatalog<BaseballBotDef>&   getBots() const { return _botCatalog; }

    private:
        static constexpr const utf8* kXMLRootName = "BaseballCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<BaseballCatalog> _elementRows{};
        BaseballRules                        _rules{ _elementRows.addRequired<&BaseballCatalog::_rules>( "Rules" ) };
        BaseballFieldDef                     _field{ _elementRows.addRequired<&BaseballCatalog::_field>( "Field" ) };
        BaseballZoneDef                      _zone{ _elementRows.addRequired<&BaseballCatalog::_zone>( "Zone" ) };
        BallDef                              _ball{ _elementRows.addRequired<&BaseballCatalog::_ball>( "Ball" ) };
        FieldPlayerRules                     _body{ _elementRows.addRequired<&BaseballCatalog::_body>( "Body" ) };
        GameCatalog<BaseballPitchDef>        _pitchCatalog{ _elementRows.add<&BaseballCatalog::_pitchCatalog>( "Pitch" ) };
        BaseballDeliveryDef                  _delivery{ _elementRows.addRequired<&BaseballCatalog::_delivery>( "Delivery" ) };
        BaseballSwingDef                     _swing{ _elementRows.addRequired<&BaseballCatalog::_swing>( "Swing" ) };
        BaseballFieldingDef                  _fielding{ _elementRows.addRequired<&BaseballCatalog::_fielding>( "Fielding" ) };
        BaseballRunningDef                   _running{ _elementRows.addRequired<&BaseballCatalog::_running>( "Running" ) };
        GameCatalog<BaseballBotDef>          _botCatalog{ _elementRows.add<&BaseballCatalog::_botCatalog>( "Bot" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, BaseballCatalog );
} // namespace sw
