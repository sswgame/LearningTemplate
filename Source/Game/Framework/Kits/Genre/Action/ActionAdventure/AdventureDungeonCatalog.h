/**
 * @file AdventureDungeonCatalog.h
 * @brief 고전 젤다의 던전 규칙입니다. 던전마다 작은 열쇠, 보스 열쇠, 지도, 나침반이 있고, 열쇠로 여는 문과 아이템(갈고리, 폭탄, 활)이 조건인 문(기반 `LockDef`), 보물 상자, 장치 회로(기반 기믹 회로 `Gimmick` — 스위치, 눌림판, 시간제 스위치, 횃불 그룹)를 다룹니다.
 * @details 방 그래프는 기반 `AreaGraph` 가 가진다. 이 파일은 문이나 장치가 풀릴 때 `GameFlags` 플래그를 세우고, 그래프 연결의 `requires` 에 그 플래그 이름을 적으면 길이 열린다(`<Link from="hall" to="cell" requires="forest.door1"/>`).
 *          그래서 문 하나의 정의가 두 곳에 나뉘어 있다. 그래프는 "어디로 이어지는가"를 적고, 이 카탈로그는 "무엇으로 여는가"를 적는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class AreaGraph;
    class GameFlags;
    class ItemStackList;
    class XMLNode;

    /** @brief 보물 상자 하나입니다. 아이템 `SmallKey`, `BossKey`, `Map`, `Compass` 는 던전이 가져가고, 나머지는 게임에 넘깁니다. */
    REFLECT()
    struct AdventureTreasureDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY()
        hashed_string _area{}; ///< 상자가 놓인 방(나침반이 지도에 표시한다)
        PROPERTY( Required )
        hashed_string _item{};
        PROPERTY( Required, FlagUse = "ReadSet" )
        FlagName _flag{}; ///< 열린 상자 플래그
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    /**
     * @brief 세계에 놓인 장치 하나입니다(`<Device id at needs/>`). 플레이어가 곁에서 쓰면 회로에 사용 하나가 들어간다.
     * @details id 가 곧 회로의 트리거 노드(`Interaction`)다 — `<Gimmick>` 에 `<Node>` 를 따로 적지 않고 `<Wire from="id.OnUsed" …>` 로 잇는다(장치 하나를 더할 때 적는 곳이 이 줄 하나다).
     */
    REFLECT()
    struct AdventureDevicePlacement
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f }; ///< 평면 (x, z)
        PROPERTY( Name = "needs", FlagUse = "Read" )
        FlagName _toolFlag{}; ///< 이 플래그(얻은 도구)가 있어야 움직인다. 비면 맨손으로 움직인다
    };

    /** @brief 던전 하나입니다. */
    REFLECT()
    struct SW_KIT_API AdventureDungeonDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _region{}; ///< `AreaGraph` 의 지역(지도가 한 번에 드러내는 단위)
        PROPERTY( XMLForm = Repeated, Name = "Lock" )
        vector<LockDef> _listDoor{}; ///< 문. 열쇠는 던전 열쇠 `SmallKey`(쓰면 하나 준다) · `BossKey` 만 적는다
        PROPERTY( XMLForm = Repeated, Name = "Treasure" )
        vector<AdventureTreasureDef> _listTreasure{};
        PROPERTY( XMLForm = Repeated, Name = "Device" )
        vector<AdventureDevicePlacement> _listDevice{}; ///< 도구로 움직이는 장치. 회로에 같은 id 의 `Interaction` 노드로 들어간다
        /// @brief 장치 회로(`<Gimmick>`). 스위치 · 눌림판 · 시간제 스위치 · 횃불은 트리거 노드이고, `Flag` 노드의 출력이 장치가 풀린 플래그다. 노드가 없으면 장치가 없다
        GimmickDef _circuit{};

        const LockDef*              findDoor( const hashed_string& id ) const;
        const AdventureTreasureDef* findTreasure( const hashed_string& id ) const;
    };

    /**
     * @class AdventureDungeonCatalog
     * @brief 다음 형식의 XML 을 읽는 카탈로그입니다. `<AdventureDungeons><Dungeon id="forest" region="ForestTemple"><Lock id="d1" key="SmallKey" flag="forest.d1"/>
     *        <Lock id="boss" key="BossKey" consumeKey="false" flag="forest.boss"/><Lock id="crack" flag="forest.crack" requires="bombs>=1"/><Treasure id="c1" area="hall" item="SmallKey" flag="forest.c1"/>
     *        <Gimmick stepTime="0.25"><Node id="torch" type="Interaction"/><Node id="lit" type="Counter" target="2" window="6"/><Node id="torchFlag" type="Flag" flag="forest.torches"/>
     *        <Wire from="torch.OnUsed" to="lit.Count"/><Wire from="lit.Reached" to="torchFlag.In"/></Gimmick></Dungeon></AdventureDungeons>`
     * @details 장치는 따로 정의 형식을 두지 않고 기믹 회로로 적는다(스위치는 Interaction → Latch, 시간제 스위치는 Interaction → Pulse, 눌림판은 PressurePlate, 횃불은 Interaction → Counter 의 window).
     *          회로는 읽을 때 기본 레지스트리(`GimmickNodeRegistrySubsystem`)로 검증하고, 틀리면 그 던전을 넣지 않는다.
     *          플레이어가 세계에서 쓰는 장치는 `<Device id="wheel" at="26,0" needs="shrine.tool.fork"/>` 로 놓는다 — 자리와 필요한 도구만 적고, 회로는 `<Wire from="wheel.OnUsed" …>` 로 잇는다.
     */
    class SW_KIT_API AdventureDungeonCatalog : public GameCatalog<AdventureDungeonDef, XMLCatalog<AdventureDungeonCatalog>>
    {
        friend class XMLCatalog<AdventureDungeonCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<AdventureDungeonCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".dungeons.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AdventureDungeonCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "AdventureDungeonCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

    private:
        static constexpr const utf8* kXMLRootName = "AdventureDungeons"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadDungeon( const XMLNode& dungeonNode, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<AdventureDungeonCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, AdventureDungeonCatalog );

    /** @brief 문 열기 결과입니다. */
    ENUM()
    enum class AdventureDoorResult : uint8
    {
        Opened = 0,
        AlreadyOpen,
        UnknownDoor,
        NeedSmallKey,
        NeedBossKey,
        ConditionNotMet,
    };

    /** @brief 던전 알림 종류입니다. */
    ENUM()
    enum class AdventureDungeonEventType : uint8
    {
        DoorOpened = 0,
        TreasureOpened,    ///< `_item` 과 `_count` 가 나온 것
        DeviceActivated,   ///< 회로의 `Flag` 노드가 켜졌다(플래그 1)
        DeviceDeactivated, ///< `Flag` 노드가 꺼졌다(눌림판에서 내려왔거나 시간이 다 됐다)
    };

    /** @brief 던전 알림 하나입니다. */
    struct AdventureDungeonEvent
    {
        hashed_string             _dungeon{};
        hashed_string             _id{}; ///< 문, 상자의 id. 장치 알림은 회로의 `Flag` 노드 id
        hashed_string             _item{};
        int32                     _count{ 0 };
        AdventureDungeonEventType _type{ AdventureDungeonEventType::DoorOpened };
    };

    /**
     * @class AdventureDungeonState
     * @brief 모든 던전의 진행 상태와 장치 회로입니다. 열린 문, 상자, 풀린 장치는 `GameFlags` 에 있으므로 플래그 세이브가 곧 던전 세이브입니다.
     *        열쇠 개수 같은 `AdventureDungeonState::Progress` 와 회로 상태(`Gimmick::serializeState`)만 따로 저장합니다.
     * @details 시간은 `update` 로만 흐른다(결정적). 트리거 입력은 다음 `update` 의 첫 스텝에 반영된다(회로 규칙). 카탈로그는 빌려 쓴다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API AdventureDungeonState
    {
    public:
        /** @brief 던전 하나의 진행 상태입니다(세이브 대상). 열쇠는 던전마다 따로 세므로 다른 던전의 열쇠로는 열 수 없습니다. */
        struct Progress
        {
            int32 _smallKeyCount{ 0 };
            int32 _smallKeyUsedCount{ 0 };
            uint8 _bBossKey{ SW_FALSE };
            uint8 _bMap{ SW_FALSE };
            uint8 _bCompass{ SW_FALSE };
        };

        /** @brief 장치 쓰기 한 번의 결과입니다. `_pDevice` 는 손이 닿은 가장 가까운 장치(없으면 nullptr)이고, `_bUsed` 는 그것을 움직였는지입니다(도구가 없으면 거짓). */
        struct DeviceUse
        {
            const AdventureDevicePlacement* _pDevice{ nullptr };
            bool                            _bUsed{ false };
        };

        REFLECT_BODY( DevReflect );
        /** @brief 카탈로그의 던전마다 새 상태를 만듭니다. 기본 생성자가 없다: 카탈로그 없는 상태를 형식으로 만들 수 없으므로 메서드가 널을 검사하지 않는다. 카탈로그는 이 상태보다 오래 살아야 한다. */
        explicit AdventureDungeonState( const AdventureDungeonCatalog& catalog );

        /** @brief 작은 열쇠를 줍습니다. 상자 밖에서 줍는 경우로, 적이 떨어뜨린 열쇠가 해당합니다. 모르는 던전이면 false 를 반환합니다. */
        bool addSmallKey( const hashed_string& dungeonID, int32 count = 1 );
        /** @brief 문을 엽니다. 작은 열쇠 문은 열쇠 하나를 씁니다. */
        AdventureDoorResult openDoor( const hashed_string& dungeonID, const hashed_string& doorID, GameFlags& flags );
        /**
         * @brief 상자를 엽니다. 던전 아이템(작은 열쇠, 보스 열쇠, 지도, 나침반)은 던전이 가져가고, 나머지는 @p outReward 에 더합니다.
         * @return 처음 열었으면 true 입니다(모르는 상자나 이미 연 상자는 false).
         */
        [[nodiscard]] bool openTreasure( const hashed_string& dungeonID, const hashed_string& treasureID, GameFlags& flags, ItemStackList& outReward );
        /** @brief 지도가 있으면 던전 지역의 방을 모두 드러내고, 새로 드러난 방 수를 반환합니다. 지도가 없으면 0 입니다. */
        int32 revealMap( const hashed_string& dungeonID, AreaGraph& areaGraph ) const;
        /** @brief 나침반이 있으면 아직 열지 않은 상자를 @p outListTreasure 에 담습니다. 나침반이 없으면 목록을 비웁니다. */
        void collectCompassMarker( const hashed_string& dungeonID, const GameFlags& flags, vector<const AdventureTreasureDef*>& outListTreasure ) const;

        /** @brief 트리거 노드의 수준 값을 넣습니다(눌림판 위의 무게, 신호). 모르는 던전 · 노드이거나 트리거가 아니면 false 입니다. */
        bool setTriggerValue( const hashed_string& dungeonID, const hashed_string& nodeID, float32 value );
        /**
         * @brief 평면 자리 @p position 에서 @p reach 안의 가장 가까운 장치(`<Device>`)를 씁니다 — 그 장치의 회로 노드에 사용 하나를 넣는다(결과는 다음 `update` 스텝에 난다).
         * @details 장치의 도구 플래그(`needs`)가 @p flags 에 없으면 쓰지 못한다. 더 먼 다른 장치로 넘어가지 않는다(손이 닿은 것이 답이다). 모르는 던전이면 닿은 장치가 없다.
         */
        [[nodiscard]] DeviceUse useDevice( const hashed_string& dungeonID, const float2& position, float32 reach, const GameFlags& flags );
        /** @brief 시간을 흘려 회로를 고정 스텝으로 돌립니다. 스텝마다 출력이 바뀐 `Flag` 노드의 플래그를 1 · 0 으로 쓰고 알림을 쌓습니다. */
        void update( GameSeconds frameTime, GameFlags& flags );
        /** @brief 쌓인 알림을 @p outListEvent 뒤에 붙이고 비웁니다. */
        void pollEvents( vector<AdventureDungeonEvent>& outListEvent );

        const Progress* findProgress( const hashed_string& dungeonID ) const;
        /** @brief 던전의 장치 회로입니다(노드 출력 · 상태를 읽는다). 모르는 던전이면 nullptr, 장치가 없는 던전이면 만들지 않은 회로(`isBuilt` 가 거짓)입니다. */
        const Gimmick* findCircuit( const hashed_string& dungeonID ) const;

        /**
         * @brief 던전마다 id, 진행(열쇠, 지도, 나침반), 회로 상태를 씁니다.
         *        열린 문, 상자, 장치 플래그는 빌려 온 `GameFlags` 의 것이라 싣지 않습니다. 카탈로그는 생성 때 받은 것을 쓰고, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 카탈로그에 없는 던전, 종류가 바뀐 회로 노드(`GimmickStateMatch::Mismatch`), 깨진 바이트면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 던전 하나의 지금 상태입니다. */
        struct DungeonState
        {
            Progress                   _progress{};
            Gimmick                    _circuit{};
            vector<GimmickFlagBinding> _listFlag{}; ///< 회로를 지을 때 모은다(노드 순서)
        };

        /** @brief 던전의 지금 상태입니다. @p ppOutDef 가 있으면 정의도 줍니다. 모르는 던전이면 nullptr 입니다. */
        const DungeonState* findRuntime( const hashed_string& dungeonID, const AdventureDungeonDef** ppOutDef ) const;
        DungeonState*       findRuntime( const hashed_string& dungeonID, const AdventureDungeonDef** ppOutDef );
        /** @brief 트리거 노드 @p nodeID 가 있는 회로입니다. 모르는 던전 · 노드이거나 트리거가 아니면 nullptr 입니다. */
        Gimmick* findTriggerCircuit( const hashed_string& dungeonID, const hashed_string& nodeID, int32& outNode );
        void     pushEvent( AdventureDungeonEventType type, const hashed_string& dungeonID, const hashed_string& id, const hashed_string& item = hashed_string{},
                            int32 count = 0 );

        /** @brief 장치 회로의 트리거 노드에 충격을 더합니다(스위치를 치거나 횃불에 불을 붙인다 — `Interaction` 은 한 번 쓴 것). 모르는 던전 · 노드이거나 트리거가 아니면 false 입니다. */
        FUNCTION( TestCallable )
        bool addTriggerImpulse( const hashed_string& dungeonID, const hashed_string& nodeID, float32 amount = 1.0f );

    private:
        const AdventureDungeonCatalog*            _pCatalog;
        vector<DungeonState>                      _listRuntime; ///< 카탈로그의 던전 순서
        NotificationBuffer<AdventureDungeonEvent> _eventBuffer;
    };
} // namespace sw
