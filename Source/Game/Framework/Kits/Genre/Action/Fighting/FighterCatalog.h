/**
 * @file FighterCatalog.h
 * @brief 철권 같은 3D 격투의 캐릭터 데이터입니다. 기반 `MoveCatalog` 의 프레임 데이터에 커맨드(철권 표기), 시작 자세, 조건, 스트링, 콤보 성질을 붙입니다.
 *        체력, 걷기, 몸 크기, 횡이동, 점프 수치도 여기에 둡니다.
 * @details 정의 구조체는 리플렉션 스키마다 — 기본값은 초기값, 범위는 `PROPERTY( Min · Max )`, 필수는 `Required` 이고 `XMLFields::readProperties` 가 읽는다.
 *          커맨드 표기 · 자세 목록 · 프레임 데이터처럼 칸 하나로 담지 않는 값은 손으로 읽는다.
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
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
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

    /** @brief 캐릭터의 기술 하나입니다. 프레임 데이터, 기술을 내는 방법, 맞았을 때의 콤보 성질을 담습니다. */
    REFLECT()
    struct FighterMove
    {
        REFLECT_BODY();

        MoveFrameData _frame{};   ///< 기반 프레임 데이터(`_frame._id` 가 이 기술의 id, 속성 `id` · `frames`)
        InputCommand  _command{}; ///< 커맨드(우선도 포함, 속성 `command` · `priority` · `maxGap`)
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
        // 아래 칸은 데이터 속성이다. 읽기가 `_command` · `_frame` · `_breakButtons` 로 옮긴다.
        PROPERTY( Required, Name = "id" )
        hashed_string _moveID{};
        PROPERTY( Name = "command" )
        string _commandNotation{};
        PROPERTY( Name = "frames" )
        hashed_string _framesID{}; ///< 기반 프레임 데이터 id. 비면 기술 id 다
        PROPERTY( Name = "priority", Min = 0 )
        int32 _commandPriority{ InputCommand{}._priority };
        PROPERTY( Name = "maxGap", Min = 1 )
        int32 _commandMaxGap{ InputCommand{}._maxGap };
        PROPERTY( Name = "breakButtons" )
        string _breakButtonsNotation{}; ///< 커맨드 표기("1" 또는 "1+2")
        PROPERTY( Name = "from" )
        vector<FighterPosture> _fromList{ FighterPosture::Standing }; ///< 기술을 낼 수 있는 자세(`from="Standing,Crouching"`). `_stance` 를 적은 기술은 읽기가 `Stance` 하나로 바꾼다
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
        bool allowsPosture( FighterPosture posture ) const { return VectorUtil::contains( _fromList, posture ); }
        /** @brief 투사체를 쏘는 기술인지 반환합니다. */
        bool isProjectile() const { return _projectileSpeed > 0.0f; }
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
        vector<FighterMove>   _moves{};
        vector<hashed_string> _stances{};      ///< 기술들이 쓰는 고유 자세 이름(상태 저장은 이 목록의 인덱스를 쓴다)
        InputCommand          _sidestepUp{};   ///< 화면 안쪽 횡이동(속성 `sidestep`, 평면이 아니면 반드시 적는다 — 보통 "u")
        InputCommand          _sidestepDown{}; ///< 화면 바깥쪽 횡이동(속성 `sidestepDown`, 평면이 아니면 반드시 적는다 — 보통 "d,n")
        InputCommand          _jump{};         ///< 앞 점프(속성 `jump`, 평면이 아니면 반드시 적는다 — 보통 "u/f")
        InputCommand          _airDash{};      ///< 공중 대시(속성 `airDash`, `airDashes` 가 1 이상이면 반드시 적는다 — 보통 "f,f")
        /**
         * @brief 평면 2D 캐릭터입니다(카탈로그 루트의 `planar`). 횡이동이 없어 두 몸이 x 축 위에만 서고, 위 방향(7 · 8 · 9)이 뒤 · 제자리 · 앞 점프입니다.
         * @details 세 이동 커맨드(`sidestep` · `sidestepDown` · `jump`)를 받지 않는다. 평면 여부가 다른 두 캐릭터로는 대전을 열지 못한다(`FightingMatch::initialize`).
         */
        bool _bPlanar{ false };
        /**
         * @brief 바꿔 드는 장비(`<Weapon combo="…"/>`)입니다. 기술 카탈로그의 콤보를 복사해 오며, 첫 장비로 라운드를 시작합니다.
         * @details 콤보의 `moves` 는 그 장비를 들었을 때만 나가고(어느 장비에도 없는 기술은 늘 나간다), `switchMove` 는 그 장비로 바꾸는 진입 기술이라
         *          다른 장비를 들었고 전환 쿨다운(`switchCooldown`)이 끝났을 때 나갑니다. 지금 기술의 캔슬 창에 진입 기술이 있으면 전환으로 캔슬합니다.
         *          `switchMove` 가 없는 콤보는 시작 스타일입니다 — 대전 앞에서 하나를 골라 끝까지 듭니다(`isStyleFighter`). 한 캐릭터에 두 종류를 섞지 않습니다.
         */
        vector<MoveComboDef> _weapons{};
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
        /** @brief 장비 줄이 시작 스타일인지 반환합니다(`_weapons`). */
        bool isStyleFighter() const { return _weapons.empty() == false && _weapons.front()._switchMove.empty(); }
        /** @brief 장비 @p weaponIndex 를 들고 기술 @p moveID 를 낼 수 있는지 반환합니다. 진입 기술은 다른 장비를 들고 @p bSwitchReady 일 때만 냅니다. */
        [[nodiscard]] bool allowsWeaponMove( int32 weaponIndex, const hashed_string& moveID, bool bSwitchReady ) const;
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

    /** @brief 캐릭터의 장비 줄(`<Weapon combo>`)의 칸입니다. 기술 카탈로그의 콤보 하나를 장비로 든다. */
    REFLECT()
    struct SW_KIT_API FighterWeaponParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _combo{}; ///< 기술 카탈로그의 `<Combo>` id
    };

    /** @brief 카탈로그 루트(`<FighterCatalog buttons moves>`)의 칸입니다. */
    REFLECT()
    struct SW_KIT_API FighterCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _buttons{}; ///< 커맨드 글의 버튼 이름(쉼표로 가른다). 적지 않으면 기본 이름
        PROPERTY()
        AssetRef<MoveCatalog> _moves; ///< 기반 기술 카탈로그 — 파일로 읽는 카탈로그는 필수다(`loadFileRoot`)
        PROPERTY()
        bool _bPlanar{ false }; ///< 이 카탈로그의 캐릭터는 평면 2D 다(`FighterDef::_bPlanar`). 기본은 횡이동이 있는 3D
    };

    /**
     * @class FighterCatalog
     * @brief 다음 형식의 XML 을 읽는 캐릭터 카탈로그입니다.
     *        `<FighterCatalog buttons="1,2,3,4" moves="guid:…"><Fighter id="kaz" name="Kaz" health="170" walkSpeed="0.03" hurtRadius="0.35" pushRadius="0.3"
     *        standHeight="1.8" crouchHeight="1.1" sidestepAngle="40" sidestepFrames="16" sidestep="u" sidestepDown="d,n" jump="u/f"
     *        jumpFrames="40" jumpHeight="1" jumpDistance="0.8">
     *        <Move id="jab" command="1" priority="0" maxGap="10" from="Standing,Crouching" stance="" enterStance="" stringOnly="false" tracking="false"
     *        screw="false" bound="false" groundHit="false" nearWall="false" rageArt="false" heatBurst="false" breakButtons="1" pushback="0.1"/>
     *        <Weapon combo="fists"/></Fighter><Stage id="ring" name="Ring" halfSize="4" startDistance="2.4"/></FighterCatalog>`     * @details 기술의 프레임 데이터는 기반 `MoveCatalog` 에서 같은 id 로 복사해 온다(`frames="다른id"` 로 다른 id 를 지정할 수 있다).
     *          파일에서 읽는 길은 공유 캐시 하나다(`SharedAssetCache<FighterCatalog>::load`) — 경로만으로 나눠 주므로 기반은 루트의 `moves`(기술 카탈로그 경로)가 정하고,
     *          로더가 그 카탈로그를 공유 캐시에서 받는다(호출하는 쪽이 문맥을 넘기지 않는다). 테스트 · 에디터 미리 보기는 `loadFromDetachedText` 에 기반을 넘긴다.
     *          파일의 기술(`frames`, 없으면 자기 id)이 `moves` 의 기술 카탈로그에 있는지는 참조 표(`data_catalog_references.xml` 의 `FighterCatalog` 줄 — `file="moves"`)가 보고,
     *          없으면 카탈로그 읽기와 팩 쿠킹이 실패한다. 표가 볼 파일이 없는 글 읽기(넘긴 기술 카탈로그)도 아래처럼 실패한다.
     *          프레임 데이터가 없거나 커맨드 · 자세 · 풀기 버튼을 읽지 못한 기술, 틀린 칸 · 횡이동 · 점프 커맨드, 겹친 id 는 오류이고 카탈로그 전체가 실패한다.
     *          `stance` 가 있으면 시작 자세는 `Stance` 다. `breakButtons` 는 커맨드 표기("1" 또는 "1+2")로 쓴다.
     *          루트에 `planar="true"` 를 적으면 평면 2D 카탈로그다 — 캐릭터는 `sidestep` · `sidestepDown` · `jump` 를 적지 않는다(적으면 오류).
     *          기본은 꺼진 칸: 캐릭터의 `airJumps` · `airDashes`(+ `airDash` 커맨드 · `airDashFrames` · `airDashDistance`), 기술의 `shield` · `projectileSpeed` · `projectileFrames` · `meterCost` · `meterGain`.
     *          투사체 기술은 판정 상자가 하나 이상이고 발생이 2 프레임 이상이며 잡기가 아니어야 한다.
     */
    class SW_KIT_API FighterCatalog : public GameCatalog<FighterDef>
    {
        friend struct AssetTypeLoader;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.fighters.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( fighters );

        FighterCatalog();

        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, const MoveCatalog& moveCatalog, string_view sourceName = {} );
        /** @brief 캐릭터를 더하고 인덱스를 돌려줍니다. 빈 id · 겹친 id 는 더하지 않고 오류입니다(`GameCatalog::tryAdd`). */
        [[nodiscard]] expected<int32> addFighter( const FighterDef& fighter );
        /** @brief 읽은 순서의 무대입니다. 없으면 무대 투표를 열 수 없습니다. */
        const vector<FighterStageDef>& getStages() const { return _stages; }
        /** @brief id 의 무대입니다. 없으면 nullptr 입니다. */
        const FighterStageDef* findStage( const hashed_string& id ) const;

    private:
        /** @brief 에셋 경로의 카탈로그를 읽습니다. 루트의 `moves` 가 가리키는 기술 카탈로그를 공유 캐시에서 받아 기반으로 씁니다. 종류의 로더(공유 캐시)만 부른다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 파일 루트 읽기입니다 — `moves` 의 기술 카탈로그를 받아 `loadRoot` 에 넘깁니다. 없거나 읽지 못하면 오류이고 실패입니다. */
        XMLElementReadResult loadFileRoot( const XMLCatalogRoot& root, ValidationContext& context );
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, const MoveCatalog& moveCatalog, ValidationContext& context );

    private:
        vector<FighterStageDef> _stages{};
    };

    /** @brief 캐릭터 카탈로그를 경로마다 한 벌 나눠 줍니다("fighters", 인스턴스화는 `FighterCatalog.cpp`). 제자리에서 다시 읽습니다(쥔 쪽은 id 로 찾는다). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, FighterCatalog );
} // namespace sw
