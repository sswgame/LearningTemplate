/**
 * @file AsymmetricHorrorRules.h
 * @brief 비대칭 공포의 데이터를 담습니다. 생존자 속도, 출혈, 치료, 발전기(시간, 인원 효율, 스킬 체크, 걷어차기 퇴행), 갈고리 단계, 판자, 창틀, 사물함, 탈출구, 붕괴, 해치,
 *        살인마(속도 비율, 공격 쿨다운, 위협 반경, 능력), 블러드포인트 범주와 행동 점수를 정의합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 발전기 수치입니다(`<Generator>`). 시간은 초, 진행량은 0..1 입니다. */
    REFLECT()
    struct AsymmetricHorrorGeneratorDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "scales", Min = 0 )
        vector<float32> _listScale{}; ///< `scales` — [n-1] 이 n명이 고칠 때의 속도 배율이다(사람이 늘수록 한 명의 몫은 줄어든다)
        PROPERTY( Min = 0.1, Units = s )
        Duration _time{ Duration::fromSeconds( 80 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _skillCheckInterval{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 0.0 )
        float32 _noiseRadius{ 60.0f }; ///< 스킬 체크를 놓치면 나는 소음 반경
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _kickPenalty{ 0.05f }; ///< 걷어차는 순간 깎는 진행량
        PROPERTY( Min = 0.0 )
        float32 _kickRegression{ 0.0025f }; ///< 걷어찬 뒤 아무도 없으면 초당 줄어드는 진행량
        PROPERTY( Min = 1 )
        int32 _maxRepairers{ 4 };
    };
} // namespace sw

namespace sw
{
    /** @brief 치료 수치입니다(`<Heal>`). */
    REFLECT()
    struct AsymmetricHorrorHealDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "scales", Min = 0 )
        vector<float32> _listScale{}; ///< `scales` — [n-1] 이 n명이 치료할 때의 속도 배율이다
        PROPERTY( Min = 0.1, Units = s )
        Duration _time{ Duration::fromSeconds( 16 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _skillCheckInterval{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 1 )
        int32 _maxHealers{ 3 };
    };
} // namespace sw

namespace sw
{
    /** @brief 스킬 체크 창에 판정 폭(`TimingWindow`)과 함께 적는 키트의 칸입니다(`<Window grade="Great" bonus="0.02">`). */
    REFLECT()
    struct AsymmetricHorrorSkillCheckWindowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _grade{};
        PROPERTY()
        optional<float32> _bonus{}; ///< 이 등급이 더하는 진행량이다. 비면 더하지 않는다
    };
} // namespace sw

namespace sw
{
    /** @brief 스킬 체크 수치입니다(`<SkillCheck>`). 창(`<Window grade early late score bonus>`)은 기반 `TimingJudge` 가 판정합니다. */
    REFLECT()
    struct AsymmetricHorrorSkillCheckDef
    {
        REFLECT_BODY();

        StatBlock _bonus{}; ///< 창의 `bonus` — 스킬 체크 등급에 따라 더하는 진행량이다
        PROPERTY( Min = 0.0, Units = s )
        Duration _leadTime{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _failPenalty{ 0.1f }; ///< 놓쳤을 때 깎는 진행량이다(폭발과 퇴행)
    };
} // namespace sw

namespace sw
{
    /** @brief 갈고리 수치입니다(`<Hook>`). */
    REFLECT()
    struct AsymmetricHorrorHookDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = s )
        Duration _stageTime{ Duration::fromSeconds( 60 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _struggleGrace{ Duration::fromSeconds( 1 ) }; ///< 2단계(몸부림)에서 몸부림을 이만큼 넘게 멈추면 희생된다
        PROPERTY( Min = 0.1, Units = s )
        Duration _wiggleTime{ Duration::fromSeconds( 16 ) }; ///< 들린 채 몸부림으로 빠져나오기까지의 시간
        PROPERTY( Min = 0.0, Units = s )
        Duration _wiggleStunTime{ Duration::fromSeconds( 3 ) };
        PROPERTY( Min = 1 )
        int32 _stages{ 3 }; ///< 이 횟수만큼 걸리면 바로 희생된다
    };
} // namespace sw

namespace sw
{
    /** @brief 판자 수치입니다(`<Pallet>`). */
    REFLECT()
    struct AsymmetricHorrorPalletDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        Duration _stunTime{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0.0 )
        float32 _stunRange{ 1.5f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _breakTime{ Duration::fromSeconds( 2.6 ) };
    };
} // namespace sw

namespace sw
{
    /** @brief 창틀 수치입니다(`<Window>`). */
    REFLECT()
    struct AsymmetricHorrorWindowDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        Duration _fastTime{ Duration::fromSeconds( 0.5 ) };
        PROPERTY( Min = "_fastTime", Units = s )
        Duration _mediumTime{ Duration::fromSeconds( 1.2 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _killerTime{ Duration::fromSeconds( 1.7 ) };
        PROPERTY( Min = 0.0 )
        float32 _fastSpeedRatio{ 0.9f }; ///< 생존자 속도의 이 비율 이상으로 달려 들어가면 빠른 넘기이다
        PROPERTY( Min = 0.0 )
        float32 _noiseRadius{ 40.0f }; ///< 빠른 넘기가 내는 소음 반경
        PROPERTY( Min = 0.0, Units = s )
        Duration _blockTime{ Duration::fromSeconds( 15 ) };
        PROPERTY( Min = 1 )
        int32 _blockCount{ 3 }; ///< 추격 중 같은 창을 이만큼 넘으면 막힌다
    };
} // namespace sw

namespace sw
{
    /** @brief 사물함 수치입니다(`<Locker>`). */
    REFLECT()
    struct AsymmetricHorrorLockerDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        Duration _searchTime{ Duration::fromSeconds( 1 ) };
    };
} // namespace sw

namespace sw
{
    /** @brief 탈출 수치입니다(`<Endgame>`). */
    REFLECT()
    struct AsymmetricHorrorEndgameDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = s )
        Duration _gateTime{ Duration::fromSeconds( 20 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _collapseTime{ Duration::fromSeconds( 120 ) };
        PROPERTY( Min = 0.0 )
        float32 _slowScale{ 0.5f }; ///< 누가 빈사나 갈고리 상태이면 붕괴가 이 배율로 흐른다
        PROPERTY( Min = 0 )
        int32 _hatchRemaining{ 1 }; ///< 남은 생존자가 이만큼이면 해치가 열린다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 판 규칙의 수치입니다. 시간은 초, 거리와 속도는 m 와 m/s, 진행량은 0..1 입니다.
     * @details 루트 속성이 이 스키마이고, 원소마다 하위 Def(발전기, 치료, 스킬 체크, 갈고리, 판자, 창틀, 사물함, 탈출)가 따로 스키마다 —
     *          원소 하나가 스키마 하나다(같은 속성 이름 `time` 이 원소마다 다른 칸이다).
     */
    REFLECT()
    struct AsymmetricHorrorRules
    {
        REFLECT_BODY();

        AsymmetricHorrorGeneratorDef  _generator{};
        AsymmetricHorrorHealDef       _heal{};
        AsymmetricHorrorSkillCheckDef _skillCheck{};
        AsymmetricHorrorHookDef       _hook{};
        AsymmetricHorrorPalletDef     _pallet{};
        AsymmetricHorrorWindowDef     _window{};
        AsymmetricHorrorLockerDef     _locker{};
        AsymmetricHorrorEndgameDef    _endgame{};
        PROPERTY( Min = 0.1 )
        float32 _survivorSpeed{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _crawlSpeed{ 0.7f }; ///< 빈사 상태에서 기어가는 속도이다
        PROPERTY( Min = 1.0 )
        float32 _hitHasteScale{ 1.5f }; ///< 맞은 직후 달아나는 속도 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _hitHasteTime{ Duration::fromSeconds( 1.8 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _bleedoutTime{ Duration::fromSeconds( 240 ) }; ///< 빈사 상태에서 혼자 죽기까지의 시간
        PROPERTY( Min = 0.1 )
        float32 _interactRange{ 1.5f };
        PROPERTY( Min = 1 )
        int32 _generatorsRequired{ 5 };
    };
} // namespace sw

namespace sw
{
    /** @brief 살인마 하나입니다. */
    REFLECT()
    struct AsymmetricHorrorKillerDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 보여 줄 이름(적지 않으면 비어 있다)
        PROPERTY( Min = 0.1 )
        float32 _speedRatio{ 1.15f }; ///< 생존자 속도에 대한 비율이다
        PROPERTY( Min = 0.1 )
        float32 _lungeRange{ 2.5f };
        PROPERTY( Min = 1.0, Max = 180.0 )
        Radians _lungeAngle{ Radians::fromDegrees( 60.0f ) }; ///< 앞에서 이 각 안의 대상만 맞는다(데이터 · 범위는 도)
        PROPERTY( Min = 0.0, Units = s )
        Duration _hitCooldown{ Duration::fromSeconds( 2.7 ) }; ///< 맞힌 뒤 칼을 닦는 시간이다
        PROPERTY( Min = 0.0, Units = s )
        Duration _missCooldown{ Duration::fromSeconds( 1.5 ) }; ///< 헛방 뒤의 쿨다운이다
        PROPERTY( Min = 0.0 )
        float32 _cooldownSpeedScale{ 0.3f }; ///< 쿨다운 동안의 속도 배율이다
        PROPERTY( Min = 0.0 )
        float32 _terrorRadius{ 32.0f }; ///< 심장 소리가 들리는 거리이다
        PROPERTY( Min = 0.0, Units = s )
        Duration _abilityCooldown{ Duration::fromSeconds( 10 ) }; ///< 능력을 쓴 때부터 다시 쓸 수 있을 때까지이다
        PROPERTY( Min = 0.0, Units = s )
        Duration _abilityDuration{}; ///< 능력이 이어지는 시간이다. 0 이면 능력이 없는 살인마이다
        PROPERTY( Min = 0.0 )
        float32 _abilitySpeedScale{ 1.0f }; ///< 능력을 쓰는 동안의 속도 배율이다
        PROPERTY( Min = 0.0 )
        float32 _abilityTerrorScale{ 1.0f }; ///< 능력을 쓰는 동안의 심장 소리 거리 배율이다(0 이면 들리지 않는다)
        PROPERTY( Min = 0.0 )
        float32 _carrySpeedScale{ 0.8f };
    };
} // namespace sw

namespace sw
{
    /** @brief 블러드포인트를 주는 행동입니다(`<Score action="...">`). 데이터의 철자가 틀리면 읽기가 오류로 멈춘다. */
    ENUM()
    enum class AsymmetricHorrorScoreAction : uint8
    {
        Repair = 0, ///< 양은 수리 진행량(고친 사람 수로 나눈다)
        SkillCheck,
        Heal,
        Rescue, ///< 갈고리에서 구했다(`rescue`)
        Escape,
        PalletStun,
        Vault,
        Hit,
        Hook,
        Sacrifice,
        Kick,
        BreakPallet,
        LockerGrab,
    };

    /** @brief 행동 하나가 주는 블러드포인트입니다. 받는 점수는 `_points` x 양(수리 진행량, 또는 1)입니다. 표에 없는 행동은 점수가 없다. */
    REFLECT()
    struct AsymmetricHorrorScoreRule
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AsymmetricHorrorScoreAction _action{ AsymmetricHorrorScoreAction::Repair };
        PROPERTY( Required )
        hashed_string _category{};
        PROPERTY( Required )
        float32 _points{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief `<Category id="Objectives" cap="8000"/>` — 블러드포인트 범주 하나의 상한입니다. */
    REFLECT()
    struct AsymmetricHorrorScoreCategoryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.0 )
        float32 _cap{ 0.0f }; ///< 0 이면 상한이 없다
    };
} // namespace sw

namespace sw
{
    /**
     * @class AsymmetricHorrorRulesCatalog
     * @brief `<AsymmetricHorrorRules survivorSpeed="4" generatorsRequired="5"><Generator time="80" scales="1,1.7,2.1,2.4" .../><Heal .../>
     *        <SkillCheck leadTime="1"><Window grade="Great" early="0.04" late="0.04" score="300" bonus="0.01"/></SkillCheck><Hook .../><Pallet .../>
     *        <Window .../><Endgame .../><Killer id="trapper" speedRatio="1.15" .../><Category id="Objectives" cap="8000"/>
     *        <Score action="Repair" category="Objectives" points="1250"/></AsymmetricHorrorRules>` 를 읽습니다.
     * @details 스킬 체크 창은 기반 `TimingJudge` 가 판정한다(이 카탈로그가 가지고 있고, 판은 빌려 쓴다). 행동은 `AsymmetricHorrorScoreAction` 이다.
     */
    class SW_KIT_API AsymmetricHorrorRulesCatalog : public XMLCatalog<AsymmetricHorrorRulesCatalog>
    {
        friend class XMLCatalog<AsymmetricHorrorRulesCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.asymhorror.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "AsymmetricHorrorRulesCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<AsymmetricHorrorRulesCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".asymhorror.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AsymmetricHorrorRules.cpp` 의 줄이 로더를 더한다). 팩의 `*.asymhorror.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        AsymmetricHorrorRulesCatalog();

        const AsymmetricHorrorRules&     getRules() const { return _rules; }
        const TimingJudge&               getJudge() const { return _judge; }
        const AsymmetricHorrorKillerDef* findKiller( const hashed_string& id ) const { return _catalogKiller.find( id ); }
        const AsymmetricHorrorScoreRule* findScoreRule( AsymmetricHorrorScoreAction action ) const;
        /** @brief 범주의 상한을 반환합니다(없으면 0 이며 상한이 없다는 뜻입니다). */
        float32 getCategoryCap( const hashed_string& category ) const { return _categoryCap.getValue( category ); }

    private:
        static constexpr const utf8* kXMLRootName = "AsymmetricHorrorRules"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadCategory( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadScore( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSkillCheck( const XMLNode& node, ValidationContext& context );

    private:
        AsymmetricHorrorRules                  _rules;
        TimingJudge                            _judge;
        GameCatalog<AsymmetricHorrorKillerDef> _catalogKiller;
        vector<AsymmetricHorrorScoreRule>      _listScoreRule;
        StatBlock                              _categoryCap;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<AsymmetricHorrorRulesCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, AsymmetricHorrorRulesCatalog );
} // namespace sw
