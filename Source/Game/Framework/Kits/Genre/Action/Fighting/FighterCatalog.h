/**
 * @file FighterCatalog.h
 * @brief 철권 같은 3D 격투의 캐릭터 데이터입니다. 기술 한 줄이 프레임 데이터(`MoveFrameData`)와 커맨드(철권 표기), 시작 자세, 조건, 게이지 비용, 스타일, 콤보 성질을 다 가집니다.
 *        체력, 걷기, 몸 크기, 횡이동, 점프 수치도 여기에 둡니다.
 * @details 정의 구조체는 리플렉션 스키마다 — 기본값은 초기값, 범위는 `PROPERTY( Min · Max )`, 필수는 `Required` 이고 `XMLFields::readProperties` 가 읽는다.
 *          커맨드 표기 · 자세 목록 · 판정 상자처럼 칸 하나로 담지 않는 값은 손으로 읽는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Input/InputCommandBuffer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLCatalogRoot;
    class XMLNode;

    /** @brief 기술을 낼 수 있는 자세입니다. */
    ENUM()
    enum class FighterPosture : uint8
    {
        Standing = 0,
        Crouching,
        Airborne, ///< 점프 중
        Stance,   ///< 캐릭터 고유 자세(`FighterMove::_stance` 로 이름을 정한다)
    };

    /**
     * @brief 캐릭터의 기술 하나입니다. 프레임 데이터(물려받은 칸)에 기술을 내는 방법과 맞았을 때의 콤보 성질을 더합니다.
     * @details 한 줄(`<Move>`)이 기술의 전부다 — EX 기술은 `command` · `meterCost` · `group="EX"` · `weapon` 을 적은 한 줄이고, 그 묶음을 여는 캔슬 창(`<Cancel groups="EX">`)은 고치지 않는다.
     */
    REFLECT()
    struct FighterMove : public MoveFrameData
    {
        REFLECT_BODY();

        InputCommand _command{}; ///< 커맨드(우선도 포함, 속성 `command` · `priority` · `maxGap`)
        PROPERTY()
        hashed_string _weapon{}; ///< 이 장비(같은 캐릭터의 `<Weapon id>`)를 들었을 때만 나간다. 비면 늘 나간다
        PROPERTY()
        hashed_string _stance{}; ///< `Stance` 자세에서만 쓰는 자세 이름
        PROPERTY()
        hashed_string _enterStance{}; ///< 기술이 끝나면 이 자세로 들어간다(비어 있으면 서기나 앉기)
        PROPERTY( Min = 0.0 )
        float32 _pushback{ 0.1f }; ///< 맞거나 막은 쪽이 밀려나는 거리
        PROPERTY( Min = 0.0 )
        float32 _projectileSpeed{ 0.0f }; ///< 0 보다 크면 투사체 기술이다. 첫 지속 프레임에 첫 판정 상자가 몸을 떠나 프레임마다 이만큼 날아가고, 몸의 상자로는 때리지 않는다
        PROPERTY( Min = 0 )
        int32  _projectileFrames{ 0 }; ///< 투사체의 수명(프레임). 투사체 기술이면 1 이상이다
        uint16 _breakButtons{ 0 };     ///< 잡기 기술에서 이 버튼을 풀기 창 안에 누르면 풀린다(`_breakButtonsNotation` 에서 만든다)
        // 아래 칸은 데이터 속성이다. 읽기가 `_command` · `_breakButtons` 로 옮긴다.
        PROPERTY( Name = "command" )
        string _commandNotation{};
        PROPERTY( Name = "priority", Min = 0 )
        int32 _commandPriority{ InputCommand{}._priority };
        PROPERTY( Name = "maxGap", Min = 1 )
        int32 _commandMaxGap{ InputCommand{}._maxGap };
        PROPERTY( Name = "breakButtons" )
        string _breakButtonsNotation{}; ///< 커맨드 표기("1" 또는 "1+2")
        PROPERTY( Name = "from" )
        vector<FighterPosture> _listFrom{ FighterPosture::Standing }; ///< 기술을 낼 수 있는 자세(`from="Standing,Crouching"`). `_stance` 를 적은 기술은 읽기가 `Stance` 하나로 바꾼다
        PROPERTY()
        bool _bStringOnly{ false }; ///< 스트링의 뒷부분이라 앞 기술의 캔슬 창 안에서만 나간다
        PROPERTY()
        bool _bTracking{ false }; ///< 추적 기술이다. 횡이동하는 상대를 따라간다(직선 기술은 시작 방향으로 고정된다)
        PROPERTY()
        bool _bScrew{ false }; ///< 스크류(토네이도)다. 공중 상대를 다시 띄워 멀리 밀어낸다(한 콤보에 한 번)
        PROPERTY()
        bool _bBound{ SW_FALSE }; ///< 바운드다. 공중 상대를 바닥에 튕긴다(한 콤보에 한 번)
        PROPERTY()
        bool _bGroundHit{ false }; ///< 다운된 상대만 고를 수 있고 다운된 상대를 때린다
        PROPERTY()
        bool _bNearWall{ false }; ///< 상대가 벽 근처일 때만 나간다
        PROPERTY()
        bool _bRageArt{ false }; ///< 레이지 아츠다. 레이지일 때 한 번 쓸 수 있고, 쓰면 레이지가 끝난다
        PROPERTY()
        bool _bHeatBurst{ false }; ///< 히트 발동 기술이다. 히트가 켜진 대전에서 라운드마다 한 번 쓴다
        PROPERTY()
        bool _bShield{ false }; ///< 실드다. 지속 프레임 동안 자세가 막는 높이의 공격을 피해 · 경직 없이 받아내고, 받아내면 닿은 것으로 쳐 `onHit` 캔슬 창(반격)이 열린다
        PROPERTY( Min = 0 )
        int32 _meterCost{ 0 }; ///< 낼 때 쓰는 파워 게이지(EX · 필살기). 게이지가 모자라면 나가지 않는다. `FightingRules::_meterMax` 를 넘으면 대전을 열지 못한다
        PROPERTY( Min = 0 )
        int32 _meterGain{ 0 }; ///< 맞히거나 막히면 차는 게이지. 맞은 쪽은 `FightingRules::_meterTakenPercent` 만큼 함께 찬다

        /** @brief @p posture 에서 낼 수 있는지 반환합니다. 자세 이름은 따로 확인합니다. */
        bool allowsPosture( FighterPosture posture ) const { return VectorUtil::contains( _listFrom, posture ); }
        /** @brief 투사체를 쏘는 기술인지 반환합니다. */
        bool isProjectile() const { return _projectileSpeed > 0.0f; }
    };

    /**
     * @brief 캐릭터가 드는 장비나 시작 스타일 하나(`<Weapon>`)입니다. 어느 기술이 이 장비의 것인지는 기술 줄의 `weapon` 이 정합니다.
     * @details `switchMove` 는 이 장비로 바꾸는 진입 기술이라 다른 장비를 들었고 전환 쿨다운이 끝났을 때 나간다. 지금 기술의 캔슬 창이 진입 기술로 이어지면 전환으로 캔슬한다.
     *          `switchMove` 가 없으면 시작 스타일이다 — 대전 앞에서 하나를 골라 끝까지 든다(`FighterDef::isStyleFighter`). 한 캐릭터에 두 종류를 섞지 않는다.
     */
    REFLECT()
    struct SW_KIT_API FighterWeaponDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 화면에 보이는 이름(스타일 고르기). 비면 id 를 보인다
        PROPERTY()
        hashed_string _switchMove{};
        PROPERTY( Name = "switchCooldown", Min = 0 )
        int32 _switchCooldownFrames{ 0 }; ///< 이 장비로 바꾼 뒤 다시 바꾸지 못하는 프레임 수
    };

    /** @brief 캐릭터 하나입니다. 길이 단위는 게임이 정합니다(테스트는 미터를 씁니다). */
    REFLECT()
    struct SW_KIT_API FighterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string                _name{};
        vector<FighterMove>   _listMove{};
        vector<hashed_string> _listStance{};   ///< 기술들이 쓰는 고유 자세 이름(상태 저장은 이 목록의 인덱스를 쓴다)
        InputCommand          _sidestepUp{};   ///< 화면 안쪽 횡이동(속성 `sidestep`, 평면이 아니면 반드시 적는다 — 보통 "u")
        InputCommand          _sidestepDown{}; ///< 화면 바깥쪽 횡이동(속성 `sidestepDown`, 평면이 아니면 반드시 적는다 — 보통 "d,n")
        InputCommand          _jump{};         ///< 앞 점프(속성 `jump`, 평면이 아니면 반드시 적는다 — 보통 "u/f")
        InputCommand          _airDash{};      ///< 공중 대시(속성 `airDash`, `airDashes` 가 1 이상이면 반드시 적는다 — 보통 "f,f")
        /**
         * @brief 평면 2D 캐릭터입니다(카탈로그 루트의 `planar`). 횡이동이 없어 두 몸이 x 축 위에만 서고, 위 방향(7 · 8 · 9)이 뒤 · 제자리 · 앞 점프입니다.
         * @details 세 이동 커맨드(`sidestep` · `sidestepDown` · `jump`)를 받지 않는다. 평면 여부가 다른 두 캐릭터로는 대전을 열지 못한다(`FightingMatch::initialize`).
         */
        bool                     _bPlanar{ false };
        vector<FighterWeaponDef> _listWeapon{}; ///< 장비나 시작 스타일(`<Weapon>`). 첫 것을 들고 라운드를 시작한다
        // 이동 커맨드의 표기입니다. 읽기가 `InputCommand` 로 옮긴다.
        PROPERTY( Name = "sidestep" )
        string _sidestepUpNotation{};
        PROPERTY( Name = "sidestepDown" )
        string _sidestepDownNotation{};
        PROPERTY( Name = "jump" )
        string _jumpNotation{};
        PROPERTY( Name = "airDash" )
        string _airDashNotation{};
        PROPERTY( Min = 1 )
        int32 _health{ 170 };
        PROPERTY( Min = 1 )
        int32 _sidestepFrames{ 16 };
        PROPERTY( Min = 2 )
        int32 _jumpFrames{ 40 };
        PROPERTY( Min = 0 )
        int32 _airJumps{ 0 }; ///< 공중에서 더 뛸 수 있는 횟수(2 단 점프는 1). 땅에서 뛸 때 다시 찬다
        PROPERTY( Min = 0 )
        int32 _airDashes{ 0 }; ///< 한 번 뛰어 쓸 수 있는 공중 대시 횟수
        PROPERTY( Min = 1 )
        int32 _airDashFrames{ 12 }; ///< 공중 대시 한 번의 길이. 그동안 높이가 그대로다
        PROPERTY( Min = 0.0 )
        float32 _walkSpeed{ 0.03f }; ///< 프레임당 이동 거리
        PROPERTY( Min = 0.01 )
        float32 _hurtRadius{ 0.35f }; ///< 허트 캡슐 반지름(옆과 앞뒤)
        PROPERTY( Min = 0.0 )
        float32 _pushRadius{ 0.3f }; ///< 서로 겹치지 않게 하는 몸 반지름
        PROPERTY( Min = 0.1 )
        float32 _standHeight{ 1.8f }; ///< 서 있을 때 허트 높이
        PROPERTY( Min = 0.1, Max = "_standHeight" )
        float32 _crouchHeight{ 1.1f }; ///< 앉았을 때 허트 높이
        PROPERTY( Min = 0.0, Max = 180.0 )
        Radians _sidestepAngle{ Radians::fromDegrees( 40.0f ) }; ///< 횡이동 한 번에 상대를 축으로 도는 각도
        PROPERTY( Min = 0.0 )
        float32 _jumpHeight{ 1.0f };
        PROPERTY()
        float32 _jumpDistance{ 0.8f };
        PROPERTY( Min = 0.0 )
        float32 _airDashDistance{ 1.2f }; ///< 공중 대시 한 번에 상대 쪽으로 가는 거리

        /** @brief id 의 기술 인덱스를 반환합니다. 없으면 −1 입니다. */
        [[nodiscard]] optional<int32> findMoveIndex( const hashed_string& moveID ) const;
        /** @brief 고유 자세 이름의 인덱스를 반환합니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findStanceIndex( const hashed_string& stance ) const;
        /** @brief 기술 @p moveID 가 진입 기술인 장비의 인덱스를 반환합니다. 진입 기술이 아니면 비어 있습니다. */
        [[nodiscard]] optional<int32> findWeaponEnteredBy( const hashed_string& moveID ) const;
        /** @brief 장비 줄이 시작 스타일인지 반환합니다(`_listWeapon`). */
        bool isStyleFighter() const { return _listWeapon.empty() == false && _listWeapon.front()._switchMove.empty(); }
        /** @brief 장비 @p weaponIndex 를 들고 기술 @p move 를 낼 수 있는지 반환합니다. 진입 기술은 다른 장비를 들고 @p bSwitchReady 일 때만 냅니다. */
        [[nodiscard]] bool allowsWeaponMove( int32 weaponIndex, const FighterMove& move, bool bSwitchReady ) const;
    };

    /** @brief 대전 무대 하나입니다(`<Stage>`). 무대 투표(`FightingMatchSetup`)가 고른 무대가 대전 규칙의 크기 · 시작 거리를 덮습니다. */
    REFLECT()
    struct SW_KIT_API FighterStageDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Min = 0.1 )
        float32 _halfSize{ 5.0f }; ///< 정사각 무대의 반 변(`FightingRules::_stageHalfSize`)
        PROPERTY( Min = 0.1 )
        float32 _startDistance{ 2.5f }; ///< 라운드 시작 때 두 캐릭터 사이 거리
    };

    /** @brief 카탈로그 루트(`<FighterCatalog buttons planar>`)의 칸입니다. */
    REFLECT()
    struct SW_KIT_API FighterCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _buttons{}; ///< 커맨드 글의 버튼 이름(쉼표로 가른다). 적지 않으면 기본 이름
        PROPERTY()
        bool _bPlanar{ false }; ///< 이 카탈로그의 캐릭터는 평면 2D 다(`FighterDef::_bPlanar`). 기본은 횡이동이 있는 3D
    };

    /**
     * @class FighterCatalog
     * @brief 다음 형식의 XML 을 읽는 캐릭터 카탈로그입니다.
     * @code
     *     <FighterCatalog buttons="1,2,3,4">
     *       <Fighter id="kaz" name="Kaz" health="170" walkSpeed="0.03" sidestep="u" sidestepDown="d,n" jump="u/f">
     *         <Move id="jab" group="Normal" command="1" meterGain="8" startup="10" active="2" recovery="14" damage="14" hitstun="20" blockstun="12" height="High">
     *           <Hitbox x="0.6" y="1.4" w="1.4" h="0.5"/><Cancel groups="Normal,EX" onHit="true"/></Move>
     *         <Move id="jab_ex" group="EX" command="1+2" priority="1" meterCost="40" weapon="gale" startup="8" active="2" recovery="18" damage="24"><Hitbox .../></Move>
     *         <Weapon id="gale" name="Gale Form"/>
     *       </Fighter>
     *       <Fighter id="jin" _base="kaz" name="Jin" health="150"/>
     *       <Stage id="ring" name="Ring" halfSize="4" startDistance="2.4"/>
     *     </FighterCatalog>
     * @endcode
     * @details 기술의 프레임 칸 · `<Hitbox>` · `<Cancel>` 은 `MoveCatalog` 의 `<Move>` 와 같은 읽기(`MoveFrameData::readChildren`)를 쓴다. 여러 캐릭터가 같은 기술을 쓰면 카탈로그 상속(`_base`)으로 받는다
     *          (기술 · 장비는 `id` 로 합친다, `data_catalog_inheritance.xml`). 캔슬 창의 `moves` · `groups`, 기술의 `weapon`, 장비의 `switchMove` 가 같은 캐릭터에 있는지는 참조 표가 본다.
     *          커맨드 · 자세 · 풀기 버튼을 읽지 못한 기술, 틀린 칸 · 횡이동 · 점프 커맨드, 겹친 id 는 오류이고 카탈로그 전체가 실패한다.
     *          `stance` 가 있으면 시작 자세는 `Stance` 다. `breakButtons` 는 커맨드 표기("1" 또는 "1+2")로 쓴다.
     *          루트에 `planar="true"` 를 적으면 평면 2D 카탈로그다 — 캐릭터는 `sidestep` · `sidestepDown` · `jump` 를 적지 않는다(적으면 오류).
     *          기본은 꺼진 칸: 캐릭터의 `airJumps` · `airDashes`(+ `airDash` 커맨드 · `airDashFrames` · `airDashDistance`), 기술의 `shield` · `projectileSpeed` · `projectileFrames` · `meterCost` · `meterGain`.
     *          투사체 기술은 판정 상자가 하나 이상이고 발생이 2 프레임 이상이며 잡기가 아니어야 한다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API FighterCatalog : public GameCatalog<FighterDef, XMLCatalog<FighterCatalog>>
    {
        friend class XMLCatalog<FighterCatalog>;

    public:
        REFLECT_BODY( DevReflect );
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.fighters.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( fighters );

        FighterCatalog();

        /** @brief 읽은 순서의 무대입니다. 없으면 무대 투표를 열 수 없습니다. */
        const vector<FighterStageDef>& getStages() const { return _listStage; }
        /** @brief id 의 무대입니다. 없으면 nullptr 입니다. */
        const FighterStageDef* findStage( const hashed_string& id ) const;

    private:
        /** @brief 캐릭터를 더하고 인덱스를 돌려줍니다. 빈 id · 겹친 id 는 더하지 않고 오류입니다(`GameCatalog::tryAdd`). */
        [[nodiscard]] FUNCTION( TestCallable )
        expected<int32> addFighter( const FighterDef& fighter );

    private:
        static constexpr const utf8* kXMLRootName = "FighterCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        vector<FighterStageDef> _listStage{};
    };

    /** @brief 캐릭터 카탈로그를 경로마다 한 벌 나눠 줍니다("fighters", 인스턴스화는 `FighterCatalog.cpp`). 제자리에서 다시 읽습니다(쥔 쪽은 id 로 찾는다). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, FighterCatalog );
} // namespace sw
