/**
 * @file BasketballCatalog.h
 * @brief 농구 3대3 한 판의 데이터(`*.basketball.xml`)입니다. 규칙 · 코트 · 공 · 슛 · 몸놀림 · 봇 난이도를 읽습니다.
 * @details 수치는 모두 `Required` 다. 빠진 칸을 코드의 기본값으로 메우지 않는다. 거리는 m, 시간은 초이고 코트 좌표는 가운데가 원점, 림은 +Z 쪽이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/PeriodClock.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Rules>` — 점수와 공격 시간입니다. */
    REFLECT()
    struct BasketballRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _scoreLimit{ 0 }; ///< 먼저 닿으면 이긴다
        PROPERTY( Required, Min = 1 )
        int32 _insideScore{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _outsideScore{ 0 }; ///< 림에서 `_arcRadius` 밖에서 던진 골
        PROPERTY( Required, Min = 1.0 )
        float32 _arcRadius{ 0.0f };
        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _shotClock{};
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _deadBallTime{}; ///< 죽은 공에서 다시 시작하기까지
        PROPERTY( Required, Min = 0.5 )
        float32 _restartGap{ 0.0f }; ///< 다시 시작할 때 수비가 맡은 공격수에게서 떨어져 서는 거리
    };

    /** @brief 공격 대형의 자리 하나입니다. */
    REFLECT()
    struct BasketballSpotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float2 _position{}; ///< 땅(XZ)
    };

    /** @brief `<Field>` — 코트의 도형입니다. 첫 `<Spot>` 이 공을 들고 다시 시작하는 자리다. */
    REFLECT()
    struct BasketballFieldDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "Bounds" )
        FieldBounds _bounds{};
        PROPERTY( Required )
        float3 _rimCenter{};
        PROPERTY( Required, Min = 0.1 )
        float32 _rimRadius{ 0.0f }; ///< 관의 가운데까지
        PROPERTY( Required, Min = 0.005 )
        float32 _rimHalfThickness{ 0.0f };
        PROPERTY( Required )
        float3 _boardMin{};
        PROPERTY( Required )
        float3 _boardMax{};
        PROPERTY( Required )
        float2 _polePosition{}; ///< 땅(XZ)
        PROPERTY( Required, Min = 0.01 )
        float32 _poleRadius{ 0.0f };
        PROPERTY( Name = "FloorSurface" )
        BallSurfaceDef _floorSurface{};
        PROPERTY( Name = "BoardSurface" )
        BallSurfaceDef _boardSurface{};
        PROPERTY( Name = "RimSurface" )
        BallSurfaceDef _rimSurface{};
        PROPERTY( XMLForm = Repeated, Name = "Spot" )
        vector<BasketballSpotDef> _listSpot{};
    };

    /**
     * @brief `<Shot>` — 슛의 발사 오차와 포물선입니다. 들어가는지는 공의 물리가 정한다.
     * @details 오차(m) = 창을 벗어난 시간 × `_timingError` + 림까지의 거리 × `_distanceError` + 붙은 정도 × `_pressureError`. 능력치 shooting 이 거리 몫을, 상대의 defense 가 붙은 몫을 바꾼다.
     *          창의 `score` 는 거리 몫에서 덜어 내는 백분율이다(100 이면 거리 오차가 없다).
     */
    REFLECT()
    struct BasketballShotDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _chargeTime{}; ///< 누르기 시작해 놓기에 가장 좋은 때까지
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _maxHoldTime{}; ///< 이만큼 누르면 저절로 던진다
        PROPERTY( Name = "Release" )
        TimingJudge _release{};
        PROPERTY( Required, Min = 0.0 )
        float32 _timingError{ 0.0f }; ///< m/s
        PROPERTY( Required, Min = 0.0 )
        float32 _distanceError{ 0.0f }; ///< m/m
        PROPERTY( Required, Min = 0.0 )
        float32 _pressureError{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _pressureRadius{ 0.0f }; ///< 이보다 먼 수비는 슛을 방해하지 못한다
        PROPERTY( Required, Min = 0.0 )
        float32 _spin{ 0.0f }; ///< 라디안/초
        PROPERTY( Required, Min = 0.1 )
        float32 _apexClearance{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _apexPerDistance{ 0.0f }; ///< 멀수록 높이 띄운다
        PROPERTY( Required, Min = 0.1 )
        float32 _minDistance{ 0.0f }; ///< 림 바로 밑에서는 손을 이만큼 뒤로 뺀다(공이 밑에서 림에 걸리지 않는다)
    };

    /** @brief `<Handling>` — 드리블 · 패스 · 스틸 · 블록 · 리바운드의 수치입니다. */
    REFLECT()
    struct BasketballHandlingDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _minSpeed{ 0.0f }; ///< 능력치 speed 가 0 인 선수의 최고 속력
        PROPERTY( Required, Min = 0.1 )
        float32 _maxSpeed{ 0.0f }; ///< speed 가 1 인 선수의 최고 속력
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _carrySpeedRatio{ 0.0f }; ///< handling 이 0 인 선수가 드리블할 때의 속력 비율(1 이면 느려지지 않는다)
        PROPERTY( Required, Min = 0.1 )
        float32 _handHeight{ 0.0f }; ///< 뻗은 손의 높이
        PROPERTY( Required, Min = 0.1 )
        float32 _carryHeight{ 0.0f }; ///< 드리블하는 손의 높이
        PROPERTY( Required, Min = 0.0 )
        float32 _carryOffset{ 0.0f }; ///< 드리블하는 공이 몸 앞으로 떨어진 거리
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _carryPeriod{}; ///< 공이 한 번 튀었다 돌아오는 시간
        PROPERTY( Required, Min = 0.1 )
        float32 _catchRadius{ 0.0f };
        PROPERTY( Required, Min = 0.05 )
        float32 _interceptRadius{ 0.0f }; ///< 날아가는 패스를 상대가 가로챌 수 있는 거리
        PROPERTY( Required, Min = 0.0 )
        float32 _reboundReach{ 0.0f }; ///< 능력치 rebound 가 1 이면 이만큼 더 멀리서 먼저 잡는다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _throwDelay{}; ///< 던진 선수가 제 공을 다시 잡지 못하는 시간
        PROPERTY( Required, Min = 0.1 )
        float32 _passHeight{ 0.0f };
        PROPERTY( Required, Min = 0.05 )
        float32 _passApex{ 0.0f }; ///< 패스가 가슴 높이보다 더 뜨는 높이
        PROPERTY( Required, Min = 0.1 )
        float32 _jumpHeight{ 0.0f };
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _jumpTime{}; ///< 떠서 내려오기까지
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _defenseCooldown{}; ///< 스틸 · 점프를 다시 하기까지
        PROPERTY( Required, Min = 0.1 )
        float32 _stealRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _stealChance{ 0.0f }; ///< 두 선수의 defense 와 handling 이 같을 때의 확률
        PROPERTY( Required, Min = 0.05 )
        float32 _blockRadius{ 0.0f }; ///< defense 가 1 인 선수의 손이 닿는 둘레
        PROPERTY( Required, Min = 0.1 )
        float32 _blockSpeed{ 0.0f }; ///< 쳐 낸 공의 속력
        PROPERTY( Required, Min = 0.0 )
        float32 _switchGap{ 0.0f }; ///< 다른 편이 공에 이만큼 더 가까워야 사람의 조작이 그 선수로 넘어간다
    };

    /** @brief `<Bot id="…">` — 봇 난이도 하나입니다. */
    REFLECT()
    struct BasketballBotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _thinkInterval{}; ///< 반응 시간. 선수마다 엇갈려 생각한다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _releaseError{}; ///< 놓는 때가 어긋나는 폭(±)
        PROPERTY( Required, Min = 0.0 )
        float32 _shotRange{ 0.0f }; ///< 림에서 이 안이고 비었으면 던진다
        PROPERTY( Required, Min = 0.0 )
        float32 _shotOpenness{ 0.0f }; ///< 가장 가까운 수비가 이만큼 떨어졌으면 빈 것으로 본다
        PROPERTY( Required, Min = 0.0 )
        float32 _closeRange{ 0.0f }; ///< 림에서 이 안이면 수비가 붙어도 던진다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _lateShotTime{}; ///< 공격 시간이 이만큼 남으면 어디서든 던진다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _passChance{ 0.0f }; ///< 수비가 붙었고 더 빈 편이 있을 때 한 번 생각에 패스할 확률
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _stealTryChance{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _blockTryChance{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _markDistance{ 0.0f }; ///< 맡은 상대에게서 림 쪽으로 떨어지는 거리
    };

    /**
     * @class BasketballCatalog
     * @brief `<BasketballCatalog><Rules …/><Period …/><Field …>…</Field><Ball …/><Body …/><Shot …>…</Shot><Handling …/><Bot …/></BasketballCatalog>` 를 읽습니다.
     */
    class SW_KIT_API BasketballCatalog : public XMLCatalog<BasketballCatalog>
    {
        friend class XMLCatalog<BasketballCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( basketball );

        static constexpr int32 kTeamSize = 3; ///< 한 팀의 선수 수. `<Spot>` 의 수와 같다

        BasketballCatalog();

        const BasketballRules&               getRules() const { return _rules; }
        const PeriodRules&                   getPeriod() const { return _period; }
        const BasketballFieldDef&            getField() const { return _field; }
        const BallDef&                       getBall() const { return _ball; }
        const FieldPlayerRules&              getBody() const { return _body; }
        const BasketballShotDef&             getShot() const { return _shot; }
        const BasketballHandlingDef&         getHandling() const { return _handling; }
        const GameCatalog<BasketballBotDef>& getBots() const { return _botCatalog; }

    private:
        static constexpr const utf8* kXMLRootName = "BasketballCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<BasketballCatalog> _elementRows{};
        BasketballRules                        _rules{ _elementRows.addRequired<&BasketballCatalog::_rules>( "Rules" ) };
        PeriodRules                            _period{ _elementRows.addRequired<&BasketballCatalog::_period>( "Period" ) };
        BasketballFieldDef                     _field{ _elementRows.addRequired<&BasketballCatalog::_field>( "Field" ) };
        BallDef                                _ball{ _elementRows.addRequired<&BasketballCatalog::_ball>( "Ball" ) };
        FieldPlayerRules                       _body{ _elementRows.addRequired<&BasketballCatalog::_body>( "Body" ) };
        BasketballShotDef                      _shot{ _elementRows.addRequired<&BasketballCatalog::_shot>( "Shot" ) };
        BasketballHandlingDef                  _handling{ _elementRows.addRequired<&BasketballCatalog::_handling>( "Handling" ) };
        GameCatalog<BasketballBotDef>          _botCatalog{ _elementRows.add<&BasketballCatalog::_botCatalog>( "Bot" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, BasketballCatalog );
} // namespace sw
