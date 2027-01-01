/**
 * @file GolfCatalog.h
 * @brief 골프 한 판의 데이터(`*.golf.xml`)입니다. 규칙 · 공 · 스윙 · 클럽 · 지면 · 홀 · 봇 난이도를 읽습니다.
 * @details 수치는 모두 `Required` 다. 빠진 칸을 코드의 기본값으로 메우지 않는다. 거리는 m, 시간은 초, 각은 도다. 땅 자리(XZ)는 홀마다 제 원점에서 잰다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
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
    /** @brief `<Rules>` — 타수와 시간입니다. */
    REFLECT()
    struct GolfRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 2, Max = 99 )
        int32 _strokeLimit{ 0 }; ///< 한 홀에 적는 가장 많은 타수. 닿으면 공을 집고 홀을 마친다
        PROPERTY( Required, Min = 1 )
        int32 _boundsPenalty{ 0 }; ///< 경계 밖(OB)에 떨어진 벌타
        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _shotTime{}; ///< 차례가 온 뒤 스윙을 시작해야 하는 시간. 넘기면 홀을 포기한다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _settleTime{}; ///< 공이 멈춘 뒤 다음 차례까지
        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _ballTimeLimit{}; ///< 이만큼 지나도 구르는 공은 그 자리에 선 것으로 본다(비탈에서 멈추지 않는 공)
        PROPERTY( Required, Min = 0.05 )
        float32 _holeRadius{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _holeSpeed{ 0.0f }; ///< 이보다 빠른 공은 구멍을 넘어간다(m/s)
    };

    /** @brief `<Swing>` — 스윙의 조작과 오차입니다. 누르고 있는 시간이 세기이고, 뗀 뒤 `_impactTime` 에 맞춰 다시 누르는 때가 방향을 정합니다. */
    REFLECT()
    struct GolfSwingDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _chargeTime{}; ///< 세기가 가득 차기까지
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _impactTime{}; ///< 뗀 뒤 클럽이 공에 닿기까지
        PROPERTY( Name = "Impact" )
        TimingJudge _impact{}; ///< 창의 `score` 는 방향 오차에서 덜어 내는 백분율이다(100 이면 곧게 간다)
        PROPERTY( Required, Min = 0.0, Max = 3600.0 )
        Radians _timingError{}; ///< 때가 1 초 어긋난 만큼 돌아가는 방향. 이르면 왼쪽, 늦으면 오른쪽이다
        PROPERTY( Required, Min = 0.1, Max = 1.0 )
        float32 _missPower{ 0.0f }; ///< 창을 벗어난 샷에 남는 세기의 비율
        PROPERTY( Required, Min = 0.1, Max = 1.0 )
        float32 _weakRatio{ 0.0f }; ///< 능력치 power 가 0 인 선수의 공 속력 비율
        PROPERTY( Required, Min = 1.0, Max = 360.0 )
        Radians _turnSpeed{}; ///< 방향 조절(초마다)
        PROPERTY( Required, Min = 0.1 )
        float32 _spinSpeed{ 0.0f }; ///< 회전 조절(초마다, 전체 폭은 -1 .. 1)
        PROPERTY( Required, Min = 0.0 )
        float32 _sideSpin{ 0.0f }; ///< 옆 회전을 끝까지 준 샷의 라디안/초
    };

    /** @brief `<Plan>` — 차례마다 알맞은 샷을 미리 찾는 계산입니다. 봇이 치고 사람에게는 추천으로 보인다. */
    REFLECT()
    struct GolfPlanDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _attemptCount{ 0 }; ///< 날려 보는 후보의 수. 앞 후보가 빗나간 만큼 고쳐 겨눈다
        PROPERTY( Required, Min = 1 )
        int32 _ballStepCount{ 0 }; ///< 한 걸음에 후보를 날려 보는 공 걸음 수(비용을 여러 프레임에 나눈다)
    };

    /** @brief `<Club id="…">` — 클럽 하나입니다. 먼 것부터 적고 띄움각이 0 인 것이 퍼터다. */
    REFLECT()
    struct GolfClubDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{}; ///< 화면 글(원문이 곧 번역 키다)
        PROPERTY( Required, Min = 0.1 )
        float32 _speed{ 0.0f }; ///< 가득 찬 세기의 공 속력(m/s)
        PROPERTY( Required, Min = 0.0, Max = 80.0 )
        Radians _launchAngle{};
        PROPERTY( Required, Min = 0.0 )
        float32 _backSpin{ 0.0f }; ///< 라디안/초
        PROPERTY( Required, Min = 1.0 )
        float32 _range{ 0.0f }; ///< 가득 찬 세기로 가는 거리(클럽 고르기와 첫 후보에 쓴다)

        bool isPutter() const { return _launchAngle <= Radians{}; }
    };

    /** @brief `<Ground id="…">` — 지면 종류 하나입니다. */
    REFLECT()
    struct GolfGroundDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "Surface" )
        BallSurfaceDef _surface{};
        PROPERTY( Required, Min = 0.1, Max = 1.0 )
        float32 _power{ 0.0f }; ///< 여기 놓인 공을 칠 때 남는 세기(라이 손실)
        PROPERTY( Required, Min = 0 )
        int32 _penalty{ 0 }; ///< 0 보다 크면 공이 닿는 즉시 벌타를 받고 친 자리로 돌아간다(물)
        PROPERTY( Required, Name = "green" )
        bool _bGreen{ false }; ///< 퍼터로 굴리는 곳이다
        PROPERTY( Required )
        SRGBColor _color{};
    };

    /** @brief 홀 안의 지면 구역 하나(타원)입니다. */
    REFLECT()
    struct GolfZoneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _ground{};
        PROPERTY( Required )
        float2 _position{};
        PROPERTY( Required )
        float2 _radius{}; ///< 옆 · 앞뒤 반지름
    };

    /** @brief 높이 조각 하나(둥근 언덕)입니다. 높이가 음수면 웅덩이다. */
    REFLECT()
    struct GolfHillDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float2 _position{};
        PROPERTY( Required, Min = 1.0 )
        float32 _radius{ 0.0f };
        PROPERTY( Required )
        float32 _height{ 0.0f };
    };

    /** @brief `<Hole id="…">` — 홀 하나입니다. 적은 차례로 친다. */
    REFLECT()
    struct GolfHoleDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 1 )
        int32 _par{ 0 };
        PROPERTY( Required )
        float2 _tee{}; ///< 첫 공을 놓는 자리
        PROPERTY( Required )
        float2 _pin{}; ///< 구멍 자리
        PROPERTY( Required )
        hashed_string _ground{}; ///< 구역이 덮지 않은 곳의 지면
        PROPERTY( Required, Min = 0.0 )
        float32 _windLimit{ 0.0f }; ///< 바람의 가장 센 속력(m/s). 세기와 방향은 시드가 정한다
        PROPERTY( Name = "Bounds" )
        FieldBounds _bounds{};
        PROPERTY( XMLForm = Repeated, Name = "Zone" )
        vector<GolfZoneDef> _listZone{}; ///< 겹치면 뒤에 적은 구역이다
        PROPERTY( XMLForm = Repeated, Name = "Hill" )
        vector<GolfHillDef> _listHill{}; ///< 겹치면 높이를 더한다
    };

    /** @brief `<Bot id="…">` — 봇 난이도 하나입니다. 봇도 같은 단추를 누르고, 누르는 때만 어긋난다. */
    REFLECT()
    struct GolfBotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _reactionTime{}; ///< 차례가 온 뒤 스윙을 시작하기까지(샷을 찾는 중이면 더 걸린다)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _powerError{}; ///< 세기를 떼는 때가 어긋나는 폭(±)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _impactError{}; ///< 맞는 때가 어긋나는 폭(±)
    };

    /**
     * @class GolfCatalog
     * @brief `<GolfCatalog><Rules …/><Ball …/><Swing …>…</Swing><Plan …/><Club …/><Ground …>…</Ground><Hole …>…</Hole><Bot …/></GolfCatalog>` 를 읽습니다.
     */
    class SW_KIT_API GolfCatalog : public XMLCatalog<GolfCatalog>
    {
        friend class XMLCatalog<GolfCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( golf );

        GolfCatalog();

        const GolfRules&                  getRules() const { return _rules; }
        const BallDef&                    getBall() const { return _ball; }
        const GolfSwingDef&               getSwing() const { return _swing; }
        const GolfPlanDef&                getPlan() const { return _plan; }
        const vector<GolfClubDef>&        getClubs() const { return _clubCatalog.getAll(); }
        const GameCatalog<GolfGroundDef>& getGrounds() const { return _groundCatalog; }
        const vector<GolfHoleDef>&        getHoles() const { return _holeCatalog.getAll(); }
        const GameCatalog<GolfBotDef>&    getBots() const { return _botCatalog; }

    private:
        static constexpr const utf8* kXMLRootName = "GolfCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief 홀 @p hole 의 지면 이름과 두 자리(티 · 핀)가 칠 수 있는 곳인지 봅니다. */
        void validateHole( const GolfHoleDef& hole, ValidationContext& context ) const;

    private:
        XMLCatalogFieldList<GolfCatalog> _elementRows{};
        GolfRules                        _rules{ _elementRows.addRequired<&GolfCatalog::_rules>( "Rules" ) };
        BallDef                          _ball{ _elementRows.addRequired<&GolfCatalog::_ball>( "Ball" ) };
        GolfSwingDef                     _swing{ _elementRows.addRequired<&GolfCatalog::_swing>( "Swing" ) };
        GolfPlanDef                      _plan{ _elementRows.addRequired<&GolfCatalog::_plan>( "Plan" ) };
        GameCatalog<GolfClubDef>         _clubCatalog{ _elementRows.add<&GolfCatalog::_clubCatalog>( "Club" ) };
        GameCatalog<GolfGroundDef>       _groundCatalog{ _elementRows.add<&GolfCatalog::_groundCatalog>( "Ground" ) };
        GameCatalog<GolfHoleDef>         _holeCatalog{ _elementRows.add<&GolfCatalog::_holeCatalog>( "Hole" ) };
        GameCatalog<GolfBotDef>          _botCatalog{ _elementRows.add<&GolfCatalog::_botCatalog>( "Bot" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, GolfCatalog );
} // namespace sw
