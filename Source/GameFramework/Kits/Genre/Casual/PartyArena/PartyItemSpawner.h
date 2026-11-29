/**
 * @file PartyItemSpawner.h
 * @brief 파티 미니 게임의 무작위 아이템을 생성합니다. 시드를 고정한 난수(`GameRandom`)로 간격, 위치, 종류(가중치)를 정해 원판 위에 놓고, 수명이 지나면 치우며, 가까이 온 사람이 줍습니다.
 * @details 아이템이 무엇을 하는지는 모른다. 아이템은 공통 `ItemCatalog` 에 있고, 효과 이름은 `PartyItem` 조각(`PartyItemFragment::_effect`), 수치는 아이템의 `<Stats>` 다.
 *          미니 게임이 읽는다(트램펄린 아레나는 `SuperBounce`, `Heavy`, `Shield` 를 쓴다). 이 카탈로그는 나오는 아이템과 가중치만 둔다.
 *          같은 시드와 같은 걸음이면 같은 위치에 같은 아이템이 나온다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Reference/CatalogKey.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalog.h"
#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"

namespace sw
{
    class Archive;
    class XMLNode;
    struct ItemDef;

    /**
     * @brief 파티 아이템의 아이템 조각입니다(`<Item id="anvil"><Stats duration="8" knockbackTaken="0.5"/><PartyItem effect="Heavy"/></Item>`, 공통 `ItemCatalog`).
     * @details 효과의 수치는 아이템의 `<Stats>`(`ItemDef::_stats`)다. 언리얼 Lyra 아이템 조각 자리다.
     */
    REFLECT()
    struct SW_KIT_API PartyItemFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "PartyItem";

        PROPERTY( Required )
        hashed_string _effect{}; ///< 미니 게임이 읽는 효과 이름이다
    };

    /** @brief `<Spawn item="spring" weight="3"/>` 하나입니다. 아이템은 `PartyItem` 조각이 붙은 공통 아이템이다(다른 파일이라 무대를 열 때 본다). */
    REFLECT()
    struct PartyItemSpawnEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템이 나오는 규칙입니다. */
    REFLECT()
    struct PartyItemSpawnSettings
    {
        REFLECT_BODY();

        float3 _center{};
        PROPERTY( Min = 0.0 )
        float32 _minInterval{ 4.0f };
        PROPERTY( Min = "_minInterval" )
        float32 _maxInterval{ 8.0f };
        PROPERTY( Min = 0.0 )
        float32 _lifetime{ 10.0f }; ///< 0 이면 주울 때까지 남는다
        PROPERTY( Name = "radius", Min = 0.0 )
        float32 _spawnRadius{ 6.0f }; ///< 가운데에서 이 반지름의 원판 안에 고르게 나온다
        PROPERTY( Min = 0.0 )
        float32 _height{ 1.5f }; ///< 아이템이 놓이는 높이
        PROPERTY( Min = 1 )
        int32 _maxActive{ 2 };
    };
} // namespace sw

namespace sw
{
    /** @brief 놓여 있는 아이템 하나입니다. */
    struct PartyItemInstance
    {
        float3        _position{};
        hashed_string _itemID{};
        float32       _age{ 0.0f };
        uint32        _serial{ 0 }; ///< 1 부터 나눠 준 번호이다(0 은 놓이지 않은 것)
    };
} // namespace sw

namespace sw
{
    /** @brief 아이템에 일어난 일을 알리는 이벤트입니다. */
    struct PartyItemEvent
    {
        enum class Kind : uint8
        {
            Spawned = 0,
            Expired ///< 아무도 줍지 않아 사라졌다(주운 것은 줍는 쪽이 안다)
        };
        float3        _position{}; ///< 놓인 자리
        hashed_string _itemID{};
        uint32        _serial{ 0 };
        Kind          _kind{ Kind::Spawned };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyItemSpawner
     * @brief `<PartyItems minInterval="4" maxInterval="8" lifetime="10" radius="6" height="1.5" maxActive="2"><Spawn item="spring" weight="3"/><Spawn item="anvil" weight="2"/></PartyItems>` 를 읽습니다.
     * @details 아이템의 효과 · 수치는 공통 `ItemCatalog` 의 `PartyItem` 조각과 `<Stats>` 다. 한 아이템을 두 번 적으면 오류이고 뒤의 줄을 넣지 않는다.
     */
    class SW_KIT_API PartyItemSpawner : public XMLCatalog<PartyItemSpawner>
    {
        friend class XMLCatalog<PartyItemSpawner>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<PartyItemSpawner>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".partyitems.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PartyItemSpawner.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "PartyItemSpawner", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        PartyItemSpawner();

        /**
         * @brief 규칙과 시드를 정하고 놓인 아이템을 비웁니다(정의는 남깁니다). 첫 아이템은 최소 간격 뒤에 나옵니다.
         * @return 설정이 `PROPERTY( Min )` 범위 안이면 true 입니다. 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다(값을 조용히 맞추지 않는다).
         */
        [[nodiscard]] bool initialize( const PartyItemSpawnSettings& settings, uint32 seed );
        /** @brief 나오는 아이템을 더합니다. 이미 있는 아이템이면 가중치를 바꿉니다. */
        void addEntry( const hashed_string& itemID, float32 weight );

        void update( GameSeconds frameTime );
        /** @brief @p position 에서 @p radius 안의 가장 가까운 아이템을 줍습니다. 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryPickUp( const float3& position, float32 radius, PartyItemInstance& outItem );
        void               pollEvents( vector<PartyItemEvent>& outListEvent );

        /**
         * @brief 놓인 아이템(위치, 정의 id, 나이, 번호), 난수, 다음 아이템까지 남은 시간, 다음 번호를 씁니다. 정의와 규칙은 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 모르는 아이템 id, `_maxActive` 를 넘는 수, 음수 나이, 범위 밖 번호이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief @p itemID 가 나오는 아이템이면 true 입니다. */
        bool                               hasItem( const hashed_string& itemID ) const;
        const vector<PartyItemSpawnEntry>& getEntries() const { return _listEntry; }
        const vector<PartyItemInstance>&   getInstances() const { return _listInstance; }
        const PartyItemSpawnSettings&      getSettings() const { return _settings; }
        float32                            getSpawnTimer() const { return _spawnTimer.getRemaining(); }

    private:
        static constexpr const utf8* kXMLRootName = "PartyItems"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        uint32                       loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadSpawn( const XMLNode& node, ValidationContext& context );
        const PartyItemSpawnEntry*   pickWeighted();
        void                         spawnOne();
        float32                      rollInterval();

    private:
        vector<PartyItemSpawnEntry>        _listEntry;
        vector<PartyItemInstance>          _listInstance;
        NotificationBuffer<PartyItemEvent> _eventBuffer;
        PartyItemSpawnSettings             _settings;
        GameRandom                         _random;
        Countdown                          _spawnTimer;
        uint32                             _nextSerial;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<PartyItemSpawner>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, PartyItemSpawner );
} // namespace sw
