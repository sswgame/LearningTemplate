/**
 * @file GhostCatalog.h
 * @brief 유령 사냥(루이지 맨션 장르)의 데이터를 담습니다. 손전등과 청소기 수치, 유령 종류, 저택의 방(유령, 열쇠 보상, 불 플래그), 열쇠 문(기반 `LockDef`), 가구, 부(Boo)를 정의합니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 손전등 수치입니다. 각은 원뿔의 절반입니다(데이터 · 범위는 도). */
    REFLECT()
    struct GhostFlashlightDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1 )
        float32 _range{ 8.0f };
        PROPERTY( Name = "angle", Min = 1.0, Max = 89.0 )
        Radians _halfAngle{ Radians::fromDegrees( 25.0f ) }; ///< 원뿔의 절반 각
        PROPERTY( Min = 0.1 )
        float32 _strobeRange{ 10.0f };
        PROPERTY( Name = "strobeAngle", Min = 1.0, Max = 89.0 )
        Radians _strobeHalfAngle{ Radians::fromDegrees( 40.0f ) }; ///< 스트로브 원뿔의 절반 각
        PROPERTY( Name = "strobeCharge", Min = 0.0, Units = s )
        Duration _strobeChargeTime{ Duration::fromSeconds( 1 ) }; ///< 이만큼 모아야 스트로브가 터진다(덜 모으면 헛번쩍한다)
    };

    /** @brief 청소기 수치입니다. */
    REFLECT()
    struct GhostVacuumDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "stages", Min = 0 )
        vector<float32> _listStagePower{ 10.0f }; ///< 강화 단계마다의 초당 피해이다(0단계부터 · `stages="10 16 24"`)
        PROPERTY( Name = "stageCosts", Min = 0 )
        vector<int32> _listStageCost{}; ///< 작업대에서 다음 단계를 사는 값(카탈로그 통화)이다. 0단계에서 1단계로 가는 값부터 적고, 비우면 강화를 팔지 않는다
        PROPERTY( Min = 0.1 )
        float32 _range{ 4.0f }; ///< 기절한 유령을 빨아들이기 시작할 수 있는 거리
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _alignThreshold{ 0.7f }; ///< 당기는 방향과 도망 반대 방향의 내적이 이 값 이상이면 "반대로 당긴다" 고 본다
        PROPERTY( Min = 0.0 )
        float32 _alignBonus{ 1.5f }; ///< 반대로 당길 때의 피해 배율
        PROPERTY( Name = "surgeFill", Min = 0.01, Units = s )
        Duration _surgeFillTime{ Duration::fromSeconds( 2 ) }; ///< 반대로 이만큼 당기면 순간 흡입(서지) 게이지가 찬다
        PROPERTY( Min = 0.0 )
        float32 _surgeDamage{ 40.0f };
        PROPERTY( Min = 0.0 )
        float32 _dragSpeed{ 2.0f }; ///< 유령이 플레이어를 끄는 초당 거리이다(유령의 `_pull` 배)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _dragReduction{ 0.75f }; ///< 반대로 당기면 끌림이 이 비율만큼 줄어든다
    };

    /** @brief 유령 한 종류입니다. 시간 단위는 초입니다. */
    REFLECT()
    struct GhostDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 1.0 )
        float32 _hp{ 40.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _hideTime{ Duration::fromSeconds( 2 ) }; ///< 숨어 있다가 나타날 때까지의 시간
        PROPERTY( Min = 0.0, Units = s )
        Duration _appearTime{ Duration::fromSeconds( 1.5 ) }; ///< 나타나 있다가 공격할 때까지의 시간
        PROPERTY( Min = 0.05, Units = s )
        Duration _attackTime{ Duration::fromSeconds( 1 ) }; ///< 공격 동작의 시간이다(이 끝에 맞는다). 이 동안 심장이 드러나 손전등에 기절한다
        PROPERTY( Min = 0.0 )
        float32 _attackDamage{ 8.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _stunTime{ Duration::fromSeconds( 3 ) };
        PROPERTY( Min = 0.0 )
        float32 _pull{ 1.0f }; ///< 끄는 힘 배율
        PROPERTY( Min = 0.1, Units = s )
        Duration _fleeInterval{ Duration::fromSeconds( 1 ) }; ///< 흡입 중 도망 방향을 바꾸는 간격
        PROPERTY( Min = 0 )
        int32 _coins{ 10 }; ///< 잡으면 떨어뜨리는 동전
        PROPERTY()
        bool _bStrobeOnly{ false }; ///< 보통 손전등으로는 기절하지 않는다
    };

    /** @brief 저택의 방 하나입니다(그래프는 `AreaGraph` 가 가집니다). */
    REFLECT()
    struct GhostRoomDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "key" )
        hashed_string _keyReward{}; ///< 불이 켜지면 주는 열쇠
        PROPERTY( Required )
        FlagName _lightFlag{}; ///< 불이 켜지면 1 이 되는 플래그(`lightFlag`, 필수)
        PROPERTY( Name = "ghosts" )
        vector<hashed_string> _listGhost{};
    };

    /** @brief 가구를 뒤지는 방법입니다(`<Furniture search="Vacuum,Shake">` 의 이름이기도 하다). */
    ENUM()
    enum class GhostSearchMode : uint8
    {
        Vacuum = 0, ///< 빨아들이기이다(커튼, 식탁보)
        Shake       ///< 흔들기와 살피기이다(서랍, 옷장)
    };

    /** @brief 가구 하나입니다. */
    REFLECT()
    struct GhostFurnitureDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _room{};
        PROPERTY( Name = "loot" )
        hashed_string _lootTable{};
        PROPERTY( Name = "search" )
        vector<GhostSearchMode> _listSearch{ GhostSearchMode::Vacuum, GhostSearchMode::Shake }; ///< 뒤질 수 있는 방법이다. 적지 않으면 둘 다 된다
        PROPERTY( Name = "workbench" )
        bool _bWorkbench{ false }; ///< 뒤지는 가구가 아니라 청소기 강화를 사는 작업대이다. 부가 숨지 않는다

        bool allowsSearch( GhostSearchMode mode ) const { return VectorUtil::contains( _listSearch, mode ); }
    };

    /** @brief 부(Boo) 하나입니다. 가구에 숨어 있다가 들키면 `_escapeTime` 안에 잡지 못할 때 다른 방으로 달아납니다. */
    REFLECT()
    struct HidingGhostDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _room{};
        PROPERTY()
        hashed_string _furniture{};
        PROPERTY( Min = 1.0 )
        float32 _hp{ 30.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _escapeTime{ Duration::fromSeconds( 5 ) };
    };

    /** @brief `<GhostHunt>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct GhostHuntRootDef
    {
        REFLECT_BODY();

        PROPERTY( DefaultName )
        hashed_string _currency{ "Coins" }; ///< 잡은 유령의 동전을 넣는 지갑 통화
    };

    /**
     * @class GhostCatalog
     * @brief `<GhostHunt><Flashlight range="8" angle="25" strobeRange="10" strobeAngle="40" strobeCharge="1"/>
     *        <Vacuum range="4" stages="10 16 24" alignThreshold="0.7" alignBonus="1.5" surgeFill="2" surgeDamage="40" dragSpeed="2" dragReduction="0.75"/>
     *        <Ghost id="goob" hp="40" .../><Room id="foyer" ghosts="goob,goob" key="parlorKey" lightFlag="lit.foyer"/><Lock id="parlorDoor" key="parlorKey" flag="door.parlor"/>
     *        <Furniture id="dresser" room="foyer" loot="dresserLoot" search="Shake"/><Boo id="booA" room="foyer" furniture="dresser" hp="30" escapeTime="5"/></GhostHunt>`
     *        를 읽습니다.
     */
    class SW_KIT_API GhostCatalog : public XMLCatalog<GhostCatalog>
    {
        friend class XMLCatalog<GhostCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.ghosts.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "GhostCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<GhostCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".ghosts.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `GhostCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.ghosts.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        GhostCatalog();

        const GhostFlashlightDef& getFlashlight() const { return _flashlight; }
        /** @brief 잡은 유령의 동전을 넣는 지갑 통화를 반환합니다(루트의 `currency` 이고 기본은 "Coins" 입니다). */
        const hashed_string&  getCurrency() const { return _currency; }
        const GhostVacuumDef& getVacuum() const { return _vacuum; }
        const GhostDef*       findGhost( const hashed_string& id ) const { return _ghostCatalog.find( id ); }
        const GhostRoomDef*   findRoom( const hashed_string& id ) const { return _roomCatalog.find( id ); }
        /** @brief 문(기반 `LockDef` 의 `<Lock>`)을 찾습니다. 열면 그래프 연결의 `requires` 가 그 플래그를 봅니다. */
        const LockDef*                   findDoor( const hashed_string& id ) const { return _doorCatalog.find( id ); }
        const GhostFurnitureDef*         findFurniture( const hashed_string& id ) const { return _furnitureCatalog.find( id ); }
        const vector<GhostFurnitureDef>& getFurniture() const { return _furnitureCatalog.getAll(); }
        const vector<HidingGhostDef>&    getHidingGhosts() const { return _booCatalog.getAll(); }
        [[nodiscard]] optional<int32>    findHidingGhostIndex( const hashed_string& id ) const { return _booCatalog.findIndex( id ); }

    private:
        static constexpr const utf8* kXMLRootName = "GhostHunt"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadVacuum( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadFurniture( const XMLNode& node, ValidationContext& context );

    private:
        GhostFlashlightDef             _flashlight;
        GhostVacuumDef                 _vacuum;
        GameCatalog<GhostDef>          _ghostCatalog;
        GameCatalog<GhostRoomDef>      _roomCatalog;
        GameCatalog<LockDef>           _doorCatalog;
        GameCatalog<GhostFurnitureDef> _furnitureCatalog;
        GameCatalog<HidingGhostDef>    _booCatalog;
        hashed_string                  _currency;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<GhostCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, GhostCatalog );
} // namespace sw
