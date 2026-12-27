/**
 * @file RecipeCatalog.h
 * @brief 제작 시스템입니다. 레시피 카탈로그(재료, 결과, 도구, 작업대, 레벨, 시간), 배운 레시피, 즉시 제작, 시간이 걸리는 제작 대기열을 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/deque.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class Inventory;
    class XMLNode;
    struct IItemCollector;
    struct ItemDef;

    /** @brief 아이템 하나를 정하지 않는 재료입니다. 태그와 품질이 맞는 아무 아이템이나 받습니다(`<InTag tag="Produce.Egg" minQuality="1" count="1"/>`). */
    REFLECT()
    struct SW_GAME_API RecipeTagInputDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        TagID _tag{}; ///< 하위 태그의 아이템도 받는다
        PROPERTY( Min = 0 )
        int32 _minQuality{ 0 };
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    /** @brief 레시피 하나입니다. */
    REFLECT()
    struct SW_GAME_API RecipeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _station{}; ///< 필요한 작업대(비어 있으면 어디서나 만들 수 있는 맨손 제작)
        ItemStackList _inputs;    ///< 써서 없어지는 재료(`<In item count/>`)
        ItemStackList _tools;     ///< 있어야 하지만 소모되지 않는 것(망치, 절구 — `<Tool …/>`)
        ItemStackList _outputs;   ///< `<Out …/>`
        // shortcut: 맞는 줄이 적은 아이템부터 쓰는 고르기라 서로 일부만 겹치는 줄(또는 개체 상태가 순위를 가른 칸)은 되는 조합을 놓칠 수 있다, 그런 레시피가 생기면 이분 매칭으로 올린다
        /** @brief 태그로 받는 재료(`<InTag …/>`)입니다. `_inputs` 다음에 채웁니다. 한 줄이 다른 줄을 포함하면 적은 순서는 상관없다. */
        vector<RecipeTagInputDef> _listTagInput{};
        PROPERTY( Min = 0.0 )
        float32 _time{ 0.0f }; ///< 대기열에서 걸리는 시간. `Crafter` 는 `update` 에 넘긴 단위(보통 초)를 그대로 쓴다. 게임 시간을 분 단위로 진행하는 키트에서는 분이다
        PROPERTY( Name = "level" )
        int32 _requiredLevel{ 0 };
        PROPERTY( Name = "known" )
        uint8 _bStartsKnown : 1; ///< 처음부터 아는 레시피인지 여부(아니면 설계도나 레시피 책으로 배워야 한다)
        PROPERTY( Name = "inheritEnhance" )
        uint8 _bInheritEnhance : 1; ///< 재료 개체의 가장 높은 강화 단계를 결과 장비가 잇는다
        PROPERTY( Name = "inheritSockets" )
        uint8 _bInheritSockets : 1; ///< 재료 개체에 끼운 것을 결과 장비의 맞는 칸에 옮긴다(잇지 않거나 남은 것은 가방에 돌려준다)

        RecipeDef();
        /** @brief @p count 번 치 재료(id · 태그)가 모두 있으면 true 입니다. */
        bool hasInputs( const Inventory& inventory, int32 count = 1 ) const;
        /**
         * @brief 한 번 치 재료를 꺼내 조각으로 @p outListTaken 에 덧붙입니다. 태그 재료는 다른 줄에 맞지 않는 것부터, 그다음 품질이 낮은 것부터 씁니다.
         * @details 모자라면 꺼내다 만 채로 false 다. 부르는 쪽이 `hasInputs` 로 먼저 본다.
         */
        [[nodiscard]] bool takeInputs( Inventory& inoutInventory, vector<InventorySlot>& outListTaken ) const;
    };

    /** @brief 제작할 수 있는지, 없다면 왜 없는지 나타냅니다. */
    ENUM()
    enum class CraftResult : uint8
    {
        Ok = 0,
        UnknownRecipe,
        NotLearned,
        WrongStation,
        LevelTooLow,
        MissingInputs,
        MissingTools,
        NoRoom,       ///< 결과를 넣을 공간이 없다
        InvalidCount, ///< 횟수가 1 ~ `Crafter::kMaxBatch` 밖이거나, 결과 개수 × 횟수가 int32 를 넘는다
    };

    /**
     * @class RecipeCatalog
     * @brief `<RecipeCatalog><Recipe id="potion" station="Alchemy" time="2" level="1" known="false"><In item="herb" count="2"/>
     *        <InTag tag="Produce.Egg" minQuality="1"/><Tool item="mortar"/><Out item="potion" count="1"/></Recipe></RecipeCatalog>` 를 읽습니다.
     * @details 장비를 재료로 새 장비를 만드는 조합도 레시피 하나다. 재료 개체의 강화 단계 · 끼운 것을 이을지는 `inheritEnhance` · `inheritSockets` 로 정한다.
     */
    class SW_GAME_API RecipeCatalog : public GameCatalog<RecipeDef, XMLCatalog<RecipeCatalog>>
    {
        friend class XMLCatalog<RecipeCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.recipes.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        static constexpr const utf8* kDataType = "recipes";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<RecipeCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".recipes.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `RecipeCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.recipes.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataType, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

    private:
        static constexpr const utf8* kXMLRootName = "RecipeCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadRecipe( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<RecipeCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, RecipeCatalog );

    /** @brief 대기열에서 만드는 중인 작업 하나입니다. */
    struct CraftJob
    {
        hashed_string _recipeID{};
        float32       _remaining{ 0.0f };
        int32         _count{ 1 }; ///< 남은 횟수(하나씩 끝남)
        /** @brief 남은 횟수마다 인벤토리에서 꺼낸 재료 조각(개체 상태째, 앞이 먼저 끝난다). 취소는 이것을 그대로 돌려준다. */
        vector<vector<InventorySlot>> _listUnitInput{};
    };

    /**
     * @class Crafter
     * @brief 한 캐릭터나 작업대의 제작을 담당합니다. 배운 레시피, 즉시 제작, 시간이 걸리는 대기열을 관리합니다.
     * @details 대기열은 작업을 넣을 때 재료를 모두 가져가고(취소하면 돌려준다) 하나가 끝날 때마다 결과를 인벤토리에 넣는다. 공간이 없으면 그 작업은 기다린다.
     *          레시피 카탈로그는 소유하지 않고 참조만 한다.
     */
    class SW_GAME_API Crafter
    {
    public:
        static constexpr StateFormatDesc kStateFormat{ "CRFT" };
        /** @brief 한 번에 만드는 횟수의 상한입니다. 횟수는 명령 바이트로 오므로 재료 곱(int64)과 횟수만큼 도는 재료 꺼내기를 묶는다. */
        static constexpr int32 kMaxBatch = 9999;

        /** @brief 레시피 카탈로그를 빌려 만듭니다(소유하지 않는다 — 제작기보다 오래 살아야 한다). 카탈로그 없는 제작기가 형식으로 없으므로 메서드가 널을 검사하지 않는다. 상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다. */
        explicit Crafter( const RecipeCatalog& catalog );

        void learnRecipe( const hashed_string& recipeID ) { _uniqueLearnedRecipe.insert( recipeID ); }
        bool isLearned( const hashed_string& recipeID ) const;

        /** @brief 지금 @p count 번 만들 수 있는지 판정합니다. */
        CraftResult evaluate( const hashed_string& recipeID, const Inventory& inventory, const hashed_string& station, int32 level, int32 count = 1 ) const;
        /** @brief 바로 만듭니다. 재료를 소모하고 결과를 넣습니다. 결과를 모두 넣을 자리가 없으면 재료를 되돌리고 `NoRoom` 입니다. */
        CraftResult craft( const hashed_string& recipeID, Inventory& inventory, const hashed_string& station, int32 level, int32 count = 1 );

        /** @brief 대기열에 넣습니다. 재료는 지금 가져갑니다. */
        CraftResult enqueue( const hashed_string& recipeID, Inventory& inventory, const hashed_string& station, int32 level, int32 count = 1 );
        /** @brief 대기열 @p index 를 빼고 남은 횟수의 재료를 돌려줍니다. 돌려줄 공간이 없으면 false 입니다. */
        [[nodiscard]] bool cancel( size_t index, Inventory& inventory );
        /**
         * @brief 시간을 진행합니다. 이번에 끝난 작업(레시피 id, 한 번에 하나)을 @p outListFinished 에 추가합니다.
         * @details 결과는 받는 쪽 계약(`IItemCollector`)으로 넣는다. 끝난 결과는 앞서 입구를 지난 대기열 명령의 시뮬레이션 몫이라 명령 입구를 다시 거치지 않는다(언리얼 Lyra 의 서버 쪽 `AddItemDefinition` 자리).
         *          자리는 @p bag(받는 쪽의 가방, 읽기만)으로 먼저 본다. 결과를 모두 넣을 자리가 없으면 그 작업은 기다린다.
         */
        void update( float32 deltaTime, const Inventory& bag, IItemCollector& receiver, vector<hashed_string>& outListFinished );

        const deque<CraftJob>& getQueue() const { return _listJob; }

        /**
         * @brief 배운 레시피(이름 순)와 작업 대기열(레시피 id, 남은 시간, 개수)을 씁니다. 카탈로그와 재료 처리기는 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        const RecipeCatalog*         _pCatalog;
        unordered_set<hashed_string> _uniqueLearnedRecipe;
        deque<CraftJob>              _listJob;
        /** @brief 자리가 없어 막힌 때의 가방 정체성 · 개정 번호 · 레시피입니다. 셋이 같으면 자리 판정 결과가 같아 매 프레임 가방 사본으로 다시 보지 않는다(저장하지 않는다). 토큰을 들어 주소 재사용이 없다. */
        IdentityToken _blockedBag{};
        uint32        _blockedRevision{ 0 };
        hashed_string _blockedRecipeID{};
    };
} // namespace sw
