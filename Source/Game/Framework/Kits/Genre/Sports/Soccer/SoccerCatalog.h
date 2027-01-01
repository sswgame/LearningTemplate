/**
 * @file SoccerCatalog.h
 * @brief 축구 5대5 한 판의 데이터(`*.soccer.xml`)입니다. 규칙 · 경기장 · 공 · 슛 · 공 다루기 · 골키퍼 · 봇 난이도를 읽습니다.
 * @details 수치는 모두 `Required` 다. 빠진 칸을 코드의 기본값으로 메우지 않는다. 거리는 m, 시간은 초이고 경기장 가운데가 원점, 안방 팀은 +Z 의 골을 노린다.
 *          자리(`<KickOff>` · `<Spot>`)는 공격하는 쪽이 +Z 인 좌표로 적고, 원정 팀은 부호를 뒤집어 쓴다.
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

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Rules>` — 죽은 공과 프리킥입니다. */
    REFLECT()
    struct SoccerRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _deadBallTime{}; ///< 골 · 반칙 · 구간 끝에서 다시 시작하기까지
        PROPERTY( Required, Min = 0.5 )
        float32 _freeKickGap{ 0.0f }; ///< 프리킥 때 상대가 물러나는 거리
    };

    /** @brief `<Field>` — 벽으로 둘러싼 경기장입니다. 공은 벽 · 지붕에 튕기므로 스로인 · 코너가 없다. */
    REFLECT()
    struct SW_KIT_API SoccerFieldDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 3.0 )
        float32 _halfWidth{ 0.0f }; ///< 가운데에서 옆 벽까지
        PROPERTY( Required, Min = 5.0 )
        float32 _halfLength{ 0.0f }; ///< 가운데에서 골라인까지
        PROPERTY( Required, Min = 1.0 )
        float32 _roofHeight{ 0.0f }; ///< 공이 넘지 못하는 높이
        PROPERTY( Required, Min = 0.5 )
        float32 _goalHalfWidth{ 0.0f };
        PROPERTY( Required, Min = 0.5 )
        float32 _goalHeight{ 0.0f };
        PROPERTY( Required, Min = 0.2 )
        float32 _goalDepth{ 0.0f }; ///< 골라인에서 그물까지
        PROPERTY( Name = "FloorSurface" )
        BallSurfaceDef _floorSurface{};
        PROPERTY( Name = "WallSurface" )
        BallSurfaceDef _wallSurface{};
        PROPERTY( Name = "NetSurface" )
        BallSurfaceDef _netSurface{};
        PROPERTY( XMLForm = Repeated, Name = "KickOff" )
        vector<FieldSpotDef> _listKickOff{}; ///< 킥오프 자리. 공을 받는 쪽의 첫 선수는 가운데 점으로 온다
        PROPERTY( XMLForm = Repeated, Name = "Spot" )
        vector<FieldSpotDef> _listSpot{}; ///< 공격 대형. 공이 앞뒤로 가면 따라 움직인다(`SoccerBotDef::_followRatio`)

        /** @brief 선수가 설 수 있는 땅입니다. */
        FieldBounds computeBounds() const;
    };

    /**
     * @brief `<Shot>` — 슛의 세기와 빗나감입니다. 들어가는지는 공의 물리와 골키퍼가 정한다.
     * @details 오차(m) = (골까지의 거리 × `_distanceError` + 세기² × `_powerError`) × (1 - 능력치 shooting) + 붙은 정도 × 상대의 tackling × `_pressureError`.
     */
    REFLECT()
    struct SoccerShotDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _chargeTime{}; ///< 세기가 가득 찰 때까지
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _maxHoldTime{}; ///< 이만큼 누르면 저절로 찬다
        PROPERTY( Required, Min = 1.0 )
        float32 _minSpeed{ 0.0f }; ///< 살짝 누른 슛의 속력
        PROPERTY( Required, Min = 1.0 )
        float32 _maxSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _minHeight{ 0.0f }; ///< 살짝 누른 슛이 골라인을 지나는 높이
        PROPERTY( Required, Min = 0.0 )
        float32 _maxHeight{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _postInset{ 0.0f }; ///< 끝까지 옆으로 겨눴을 때 골대 기둥에서 안쪽으로 떨어진 거리
        PROPERTY( Required, Min = 0.0 )
        float32 _distanceError{ 0.0f }; ///< m/m
        PROPERTY( Required, Min = 0.0 )
        float32 _powerError{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _pressureError{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _pressureRadius{ 0.0f }; ///< 이보다 먼 상대는 슛을 방해하지 못한다
        PROPERTY( Required, Min = 0.0 )
        float32 _curlSpin{ 0.0f }; ///< 감아차기의 옆 회전(라디안/초). 겨눈 기둥의 바깥에서 안으로 휜다
    };

    /** @brief `<Handling>` — 드리블 · 패스 · 태클 · 몸에 맞는 공의 수치입니다. */
    REFLECT()
    struct SoccerHandlingDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _minSpeed{ 0.0f }; ///< 능력치 speed 가 0 인 선수의 최고 속력
        PROPERTY( Required, Min = 0.1 )
        float32 _maxSpeed{ 0.0f }; ///< speed 가 1 인 선수의 최고 속력
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _carrySpeedRatio{ 0.0f }; ///< 공을 몰 때의 속력 비율
        PROPERTY( Required, Min = 0.0 )
        float32 _carryOffset{ 0.0f }; ///< 모는 공이 몸 앞으로 떨어진 거리
        PROPERTY( Required, Min = 0.1 )
        float32 _controlRadius{ 0.0f }; ///< 임자 없는 공을 발로 잡는 거리
        PROPERTY( Required, Min = 0.05 )
        float32 _interceptRadius{ 0.0f }; ///< 상대의 패스를 가로채는 거리
        PROPERTY( Required, Min = 0.1 )
        float32 _controlHeight{ 0.0f }; ///< 이보다 높은 공은 잡지 못한다
        PROPERTY( Required, Min = 0.1 )
        float32 _controlSpeed{ 0.0f }; ///< 이보다 빠른 공은 잡지 못하고 몸에 맞는다
        PROPERTY( Required, Min = 0.1 )
        float32 _bodyHeight{ 0.0f }; ///< 공이 맞는 몸의 높이
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _bodyRestitution{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _kickDelay{}; ///< 찬 선수가 제 공을 다시 잡지 못하는 시간
        PROPERTY( Required, Min = 0.5 )
        float32 _passArriveSpeed{ 0.0f }; ///< 패스가 받는 선수에게 닿을 때의 속력
        PROPERTY( Required, Min = 0.0 )
        float32 _passError{ 0.0f }; ///< 능력치 passing 이 0 인 선수의 방향 오차(±라디안)
        PROPERTY( Required, Min = 0.1 )
        float32 _tackleRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _tackleChance{ 0.0f }; ///< tackling 과 상대의 passing 이 같을 때의 확률
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _tackleCooldown{};
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _recoverTime{}; ///< 헛친 태클 뒤 서지 못하는 시간
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _foulChance{ 0.0f }; ///< 뒤에서 헛친 태클이 반칙일 확률
        PROPERTY( Required, Min = -1.0, Max = 1.0 )
        float32 _behindDot{ 0.0f }; ///< 상대의 앞과 태클한 쪽의 내적이 이보다 크면 뒤에서 한 태클이다(0.5 면 등 뒤 60 도 안)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _switchTime{}; ///< 다른 편이 공에 이만큼 더 빨리 닿아야 사람의 조작이 그 선수로 넘어간다
    };

    /** @brief `<Keeper>` — 골키퍼입니다. 사람이 몰지 않는다. */
    REFLECT()
    struct SoccerKeeperDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _standDistance{ 0.0f }; ///< 골라인에서 나와 서는 거리
        PROPERTY( Required, Min = 0.1 )
        float32 _minReach{ 0.0f }; ///< 능력치 keeping 이 0 인 골키퍼의 손이 닿는 거리
        PROPERTY( Required, Min = 0.1 )
        float32 _maxReach{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _handHeight{ 0.0f }; ///< 뻗은 손의 높이
        PROPERTY( Required, Min = 0.1 )
        float32 _minCatchSpeed{ 0.0f }; ///< keeping 이 0 인 골키퍼가 잡을 수 있는 가장 빠른 슛. 더 빠르면 쳐 낸다
        PROPERTY( Required, Min = 0.1 )
        float32 _maxCatchSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _parrySpeedRatio{ 0.0f }; ///< 쳐 낸 공에 남는 속력의 비율
        PROPERTY( Required, Min = 0.0 )
        float32 _parryRise{ 0.0f }; ///< 쳐 낸 공이 옆으로 1 갈 때 위로 가는 몫
        PROPERTY( Required, Min = 0.0 )
        float32 _parryForward{ 0.0f }; ///< 쳐 낸 공이 옆으로 1 갈 때 앞으로 가는 몫
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _holdTime{}; ///< 잡은 공을 편에게 굴려 주기까지
        PROPERTY( Required, Min = 0.0 )
        float32 _claimRadius{ 0.0f }; ///< 골에서 이 안의 임자 없는 공은 먼저 닿으면 나가서 잡는다
    };

    /** @brief `<Bot id="…">` — 봇 난이도 하나입니다. */
    REFLECT()
    struct SoccerBotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _thinkInterval{}; ///< 선수마다 엇갈려 생각한다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _reactionTime{}; ///< 슛이 나간 뒤 골키퍼가 움직이기까지
        PROPERTY( Required, Min = 0.1 )
        float32 _shotRange{ 0.0f }; ///< 골에서 이 안이고 비었으면 찬다
        PROPERTY( Required, Min = 0.0 )
        float32 _shotOpenness{ 0.0f }; ///< 가장 가까운 상대가 이만큼 떨어졌으면 빈 것으로 본다
        PROPERTY( Required, Min = 0.0 )
        float32 _closeRange{ 0.0f }; ///< 골에서 이 안이면 상대가 붙어도 찬다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _curlChance{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _passChance{ 0.0f }; ///< 상대가 붙었고 더 빈 편이 있을 때 한 번 생각에 패스할 확률
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _tackleTryChance{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _dodgeRadius{ 0.0f }; ///< 앞을 막은 상대가 이 안이면 옆으로 돌아 몬다
        PROPERTY( Required, Min = 0.1 )
        float32 _markDistance{ 0.0f }; ///< 맡은 상대에게서 우리 골 쪽으로 떨어지는 거리
        PROPERTY( Required, Min = 0.1 )
        float32 _pressDistance{ 0.0f }; ///< 맡은 상대가 공을 들었을 때의 거리
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _followRatio{ 0.0f }; ///< 공격 대형이 공의 앞뒤 자리를 따라가는 비율
        PROPERTY( Required, Min = 0.1 )
        float32 _driveDistance{ 0.0f }; ///< 앞서 보고 공을 모는 거리
        PROPERTY( Required, Min = 0.0 )
        float32 _dodgeOffset{ 0.0f }; ///< 막아선 상대를 돌아갈 때 옆으로 비키는 거리
        PROPERTY( Required, Min = 0.0 )
        float32 _passOpenness{ 0.0f }; ///< `_shotOpenness` 보다 이만큼 더 비었어도 패스를 생각한다
        PROPERTY( Required, Min = 0.0 )
        float32 _forwardBonus{ 0.0f }; ///< 앞에 있는 편을 1 m 마다 이만큼 더 빈 것으로 친다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _minShotPower{ 0.0f }; ///< 봇이 차는 가장 약한 세기
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _powerSpread{ 0.0f }; ///< 셈한 세기의 이 비율에서 온 세기까지 고른다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _minAim{ 0.0f }; ///< 봇이 겨누는 가장 가운데 쪽
        PROPERTY( Required, Min = 0.0 )
        float32 _shotAngleSlope{ 0.0f }; ///< 골라인에서 1 m 떨어질 때마다 찰 수 있는 옆 폭이 느는 정도
        PROPERTY( Required, Min = 0.0 )
        float32 _shotAngleWidth{ 0.0f }; ///< 골라인 바로 앞에서 찰 수 있는 옆 폭
    };

    /**
     * @class SoccerCatalog
     * @brief `<SoccerCatalog><Rules …/><Period …/><Field …>…</Field><Ball …/><Body …/><Shot …/><Handling …/><Keeper …/><Bot …/></SoccerCatalog>` 를 읽습니다.
     */
    class SW_KIT_API SoccerCatalog : public XMLCatalog<SoccerCatalog>
    {
        friend class XMLCatalog<SoccerCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( soccer );

        static constexpr int32 kFieldCount = 4;               ///< 한 팀의 필드 선수 수. `<KickOff>` · `<Spot>` 의 수와 같다
        static constexpr int32 kTeamSize   = kFieldCount + 1; ///< 골키퍼를 넣은 수

        SoccerCatalog();

        const SoccerRules&               getRules() const { return _rules; }
        const PeriodRules&               getPeriod() const { return _period; }
        const SoccerFieldDef&            getField() const { return _field; }
        const BallDef&                   getBall() const { return _ball; }
        const FieldPlayerRules&          getBody() const { return _body; }
        const SoccerShotDef&             getShot() const { return _shot; }
        const SoccerHandlingDef&         getHandling() const { return _handling; }
        const SoccerKeeperDef&           getKeeper() const { return _keeper; }
        const GameCatalog<SoccerBotDef>& getBots() const { return _botCatalog; }

    private:
        static constexpr const utf8* kXMLRootName = "SoccerCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<SoccerCatalog> _elementRows{};
        SoccerRules                        _rules{ _elementRows.addRequired<&SoccerCatalog::_rules>( "Rules" ) };
        PeriodRules                        _period{ _elementRows.addRequired<&SoccerCatalog::_period>( "Period" ) };
        SoccerFieldDef                     _field{ _elementRows.addRequired<&SoccerCatalog::_field>( "Field" ) };
        BallDef                            _ball{ _elementRows.addRequired<&SoccerCatalog::_ball>( "Ball" ) };
        FieldPlayerRules                   _body{ _elementRows.addRequired<&SoccerCatalog::_body>( "Body" ) };
        SoccerShotDef                      _shot{ _elementRows.addRequired<&SoccerCatalog::_shot>( "Shot" ) };
        SoccerHandlingDef                  _handling{ _elementRows.addRequired<&SoccerCatalog::_handling>( "Handling" ) };
        SoccerKeeperDef                    _keeper{ _elementRows.addRequired<&SoccerCatalog::_keeper>( "Keeper" ) };
        GameCatalog<SoccerBotDef>          _botCatalog{ _elementRows.add<&SoccerCatalog::_botCatalog>( "Bot" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, SoccerCatalog );
} // namespace sw
