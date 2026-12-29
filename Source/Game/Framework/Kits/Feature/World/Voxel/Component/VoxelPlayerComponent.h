/**
 * @file VoxelPlayerComponent.h
 * @brief 복셀 월드의 1인칭 몸과 손(폰 쪽)입니다. 걷기, 점프, 헤엄(몸 충돌), 바라보는 블록 부수기(단단할수록 오래 걸립니다), 블록 놓기, 가방 · 제작 · 허기(`VoxelSurvivalState`)를 맡습니다. 같은 오브젝트에 있는 폰의 의도만 읽습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlueprint.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBody.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRayHit.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSurvivalState.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct VoxelBlockDef;
    class Archive;
    class FirstPersonCameraComponent;
    class ItemCatalog;
    class NeedCatalog;
    class RecipeCatalog;
    class PawnComponent;
    class VoxelBlockCatalog;
    class VoxelGameModeComponent;

    /**
     * @class VoxelPlayerComponent
     * @brief 플레이어 오브젝트의 게임 규칙을 맡습니다. 플레이어 오브젝트는 카메라(`FirstPersonCameraComponent`)와 같은 오브젝트입니다.
     * @details 기본 틱 그룹(`DuringPhysics`)에서 실행합니다. 같은 오브젝트의 1인칭 카메라가 `PrePhysics` 에서 폰의 조종 회전으로 시점을 정해 두므로,
     *          이 컴포넌트는 그 시점으로 걷고 블록을 겨눈 다음 `setEyePosition` 으로 눈 위치를 넘깁니다.
     *          입력은 직접 읽지 않습니다. 같은 오브젝트의 `PawnComponent` 에 있는 의도만 읽습니다.
     *          의도는 이동, 버튼(`Voxel.Jump`, `Sprint`, `Voxel.Break`, `Voxel.Place`, `Voxel.Slot1..9`, `Voxel.Recipe` · `Voxel.Craft` · `Voxel.Bag` · `Voxel.Mode`), 아날로그(`Voxel.HotbarScroll`)입니다.
     *          이 의도를 내는 쪽은 플레이어 조종자(입력 맵)이거나, 디렉터가 빙의시킨 자동 플레이 AI(`VoxelAutoPlayControllerComponent`)입니다.
     *          월드는 디렉터가 가진 것을 읽기만 합니다. 블록 바꾸기와 효과음은 모아 두었다가 틱이 끝난 뒤 게임 스레드에서 디렉터에게 넘기고,
     *          디렉터가 월드를 바꿉니다. 몸의 위치와 가방은 이 타입을 정의한 .cpp 가 모든 게임의 상태 스냅샷에 올립니다(`StatefulComponentAutoRegister`). 블록 카탈로그는 게임 서비스(`VoxelBlockCatalog`)로 읽습니다.
     */
    REFLECT( Category = "Voxel", DisplayName = "Voxel Player", Tooltip = "First-person voxel body, block breaking and placing, bag and crafting" )
    class SW_KIT_API VoxelPlayerComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( VoxelPlayerComponent ); ///< 개발 명령 `voxel.move` · `voxel.look` 이 플레이어를 찾는다(`findUnique`)

        explicit VoxelPlayerComponent( GameObject& owner );
        ~VoxelPlayerComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        // ---- 다른 컴포넌트가 읽는 값입니다(이 컴포넌트가 쓰지 않는 그룹에서 읽습니다) ----
        const VoxelBody& getBody() const { return _body; }
        /** @brief 월드가 통째로 바뀐 뒤 블록에 묻힌 몸을 위로 올립니다. 디렉터가 틱이 끝난 뒤에 부릅니다. */
        void liftOutOfBlocks( const VoxelWorld& world ) { _body.liftOutOfBlocks( world ); }
        /** @brief 발을 @p position 으로 옮깁니다. 디렉터의 블록 바꾸기처럼 틱이 끝난 뒤에만 부릅니다. */
        void teleportTo( const AbsolutePosition& position ) { _body.setPosition( position._value ); }
        /** @brief 월드가 생성된 뒤 첫 땅에 몸을 놓았으면 true 입니다. 그 전의 몸 위치는 뜻이 없습니다(상주 범위의 가운데로 쓰지 않는다). */
        bool                      isBodyPlaced() const { return _bBodyPlaced != SW_FALSE; }
        const VoxelSurvivalState& getSurvival() const { return _survival; }
        /** @brief 바라보는 블록입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetTarget( VoxelCoord& outBlock ) const;
        /** @brief 몸의 위치와 가방을 기록합니다. `ComponentStateCodec::captureObject` 가 부릅니다. 부순 · 놓은 블록 수는 상태 칸이라 씬 스냅숏이 옮긴다(`onBeginPlay` 가 덮지 않는다). */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 플레이 시작 전에 받은 상태는 `_restore` 가 들고 있다가 `onBeginPlay` 끝에 연다. 읽지 못하면 처음 위치에서 시작한다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 복원했으면 읽기 전 판의 손(쌓인 블록 편집 · 부수기 진행 · 놓기 간격)을 비웁니다. */
        void    onStateApplied( bool bRestored ) override;
        float32 getBreakProgress() const { return _breakProgress; }
        FUNCTION( Watch = "Voxel.BrokenCount", Tooltip = "Blocks the player has broken" )
        uint32 getBrokenCount() const { return _brokenCount; }
        FUNCTION( Watch = "Voxel.PlacedCount", Tooltip = "Blocks the player has placed" )
        uint32 getPlacedCount() const { return _placedCount; }
        /** @brief 겨눈 블록의 작업대 id 입니다. 겨눈 것이 없거나 작업대가 아니면 빈 글입니다. */
        FUNCTION( Watch = "Voxel.TargetStation", Tooltip = "Station id of the targeted block (empty if it is not a station)" )
        string describeTargetStation() const;
        /** @brief 눈높이 칸의 광량(0 ~ 15)입니다. 월드가 아직 없으면 0 입니다. */
        FUNCTION( Watch = "Voxel.BodyLight", Tooltip = "Light level at the player's eye cell" )
        int32 computeBodyLight() const;
        /** @brief 설계도에 담긴 블록 수입니다. */
        FUNCTION( Watch = "Voxel.BlueprintCells", Tooltip = "Blocks held in the copied blueprint" )
        uint32 getBlueprintCellCount() const { return static_cast<uint32>( _blueprint.getCells().size() ); }
        /** @brief 몸을 처음 놓은 위치입니다. 테스트와 감시 값이 걸은 거리를 측정할 때 기준으로 씁니다. */
        const AbsolutePosition& getStartPosition() const { return _startPosition; }
        FUNCTION( Watch = "Voxel.HotbarSlot", Tooltip = "Selected hotbar slot (0-based)" )
        int32 getHotbarSlot() const { return _survival.getSelectedIndex(); }
        FUNCTION( Watch = "Voxel.HeldCount", Tooltip = "Item count in the selected hotbar slot" )
        int32 getHeldCount() const { return _survival.getSelectedSlot()._count; }
        FUNCTION( Watch = "Voxel.HeldDurability", Tooltip = "Remaining durability of the held tool (0 for other items)" )
        float32 getHeldDurability() const { return _survival.getSelectedSlot()._durability; }
        FUNCTION( Watch = "Voxel.ToolLevel", Tooltip = "Enhance level of the held tool" )
        int32 getToolLevel() const { return _survival.getSelectedSlot()._enhanceLevel; }
        FUNCTION( Watch = "Voxel.CraftQueue", Tooltip = "Jobs waiting in the furnace / brewing queue" )
        int32 getCraftQueueSize() const { return _survival.getQueueSize(); }
        bool  isCreative() const { return _bCreative; }
        /** @brief 수레를 타고 미는 방향입니다. 타지 않았으면 길이 0 입니다. */
        const float3& getCartDrive() const { return _cartDrive; }
        FUNCTION( Watch = "Voxel.Health", Tooltip = "Player health (0 to 20)" )
        float32 getHealth() const { return _survival.getHealth(); }
        FUNCTION( Watch = "Voxel.Hunger", Tooltip = "Player hunger (20 is full)" )
        float32 getHunger() const { return _survival.getHunger(); }
        /** @brief 몸이 땅을 딛고 있으면 true 입니다(첫 놓기 뒤 떨어져 자리를 잡았다). */
        FUNCTION( Watch = "Voxel.OnGround", Tooltip = "1 while the player body stands on ground (it has landed after being placed)" )
        bool isBodyOnGround() const { return _body.isOnGround(); }
        /** @brief 같은 오브젝트 폰을 쥔 조종자의 종류입니다. 폰이 없으면 값이 없다. */
        FUNCTION( Watch = "Voxel.ControllerType", Tooltip = "PawnControllerType name of who possesses the player pawn (AI is the auto play controller)" )
        optional<PawnControllerType> findControllerType() const;

    private:
        static constexpr int32 kResyncDamage = -1;

        /** @brief 틱 뒤에 디렉터에 청하는 수레 일입니다. */
        ENUM()
        enum class CartRequest : uint8
        {
            None,
            Place,
            Board,
            Dismount, ///< 내려서 옆 칸에 선다
            Abandon,  ///< 죽어서 수레만 비운다
            PickUp,
        };

        /** @brief 바꿀 블록 하나입니다. 틱이 끝난 뒤 디렉터가 월드에 반영합니다. */
        struct BlockEdit
        {
            VoxelCoord      _coord{};
            VoxelBlockIndex _block{ kVoxelAirBlock };
        };

        /** @brief 폰 스키마 안의 슬롯 번호입니다. 플레이 시작 때 이름으로 한 번 찾아 둡니다(없으면 비어 있다). */
        struct IntentSlots
        {
            optional<int32> _jump{};
            optional<int32> _sprint{};
            optional<int32> _break{};
            optional<int32> _place{};
            optional<int32> _copy{};
            optional<int32> _paste{};
            optional<int32> _recipe{};
            optional<int32> _craft{};
            optional<int32> _bag{};
            optional<int32> _mode{};
            optional<int32> _arrSlot[VoxelSurvivalState::kHotbarSlotCount]{};
            optional<int32> _hotbarScroll{};
        };

    private:
        void initializeBody( const VoxelGameModeComponent& gameMode );
        /** @brief 몸을 처음 자리로 돌립니다(죽음 · 월드 밖으로 떨어짐). */
        void respawn( const VoxelGameModeComponent& gameMode );
        /** @brief 카메라의 눈 자리를 몸의 눈 자리에 맞춥니다(복셀 월드는 절대 자리라 월드 원점에서 지역으로 바꾼다). */
        void placeCameraEye( FirstPersonCameraComponent& camera );
        /** @brief 폰의 의도 이름(PROPERTY)을 슬롯 번호로 바꿉니다. 폰 스키마에 없는 이름은 모두 오류로 남기고 false 를 반환합니다. */
        [[nodiscard]] bool resolveIntentSlots( const PawnComponent& pawn );
        /** @brief 아이템 · 레시피 카탈로그를 받고 물 블록 · 처음 가방의 이름을 모두 확인해 넣습니다. 하나라도 없으면 오류를 남기고 false 를 반환합니다. */
        [[nodiscard]] bool applyStartData( const VoxelBlockCatalog& catalog );
        /** @brief 겨눈 작업대에 맞춰 레시피를 고르고 만들거나 강화합니다. 가방 교체와 창작 모드 전환도 여기서 받습니다. */
        void updateCrafting( const PawnComponent& pawn, const VoxelBlockCatalog& catalog );
        /** @brief 의도에서 이번 틱의 이동과 손동작을 읽고 핫바 슬롯을 고릅니다. */
        void readIntent( const PawnComponent& pawn, float3& outWish, bool& outbJump, bool& outbSprint, bool& outbBreak, bool& outbPlace );
        void updateTarget( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera );
        void updateBreaking( float32 deltaTime, const VoxelBlockCatalog& catalog, bool bBreakHeld );
        void placeBlock( const VoxelGameModeComponent& gameMode, const VoxelBlockCatalog& catalog );
        /** @brief 우클릭을 누른 순간의 일입니다. 침대에서 자거나 든 것을 먹었으면 true 입니다(그때는 놓지 않는다). */
        [[nodiscard]] bool useTargetOrFood( const VoxelBlockCatalog& catalog );
        /** @brief 허기를 흘리고, 체력이 다하면 처음 위치에서 다시 시작합니다. */
        void updateNeeds( float32 deltaTime, const VoxelGameModeComponent& gameMode );
        /** @brief 바라보는 몹이 블록보다 가까우면 때리고 true 입니다(그때는 캐지 않는다). */
        [[nodiscard]] bool updateAttack( float32 deltaTime, const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera, bool bAttackHeld );
        /** @brief 창작 모드에서 복사(겨눈 블록 둘레를 뜬다) · 붙여넣기(겨눈 면 앞에 놓는다)를 처리합니다. */
        void updateBlueprint( const PawnComponent& pawn, const VoxelGameModeComponent& gameMode );
        /** @brief 겨눈 수레를 좌클릭으로 걷습니다. 수레를 겨누고 있으면 true 입니다(그때는 캐지 않는다). */
        [[nodiscard]] bool updateCartBreak( const PawnComponent& pawn, const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera );
        /** @brief 겨눈 블록보다 앞이거나 겨눈 레일 위에 수레가 있으면 true 입니다. */
        [[nodiscard]] bool isCartTargeted( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera ) const;
        /** @brief 우클릭의 수레 일(내리기 · 타기 · 놓기)입니다. 우클릭을 썼으면 true 입니다. */
        [[nodiscard]] bool useCart( const VoxelGameModeComponent& gameMode, const FirstPersonCameraComponent& camera );
        void               flushCart( VoxelGameModeComponent& gameMode );
        void               scheduleFlush();
        void               flushPending();

    private:
        PROPERTY( Category = "Player", DisplayName = "Reach", Tooltip = "Blocks within this distance can be broken or built on", Min = 0.0, Units = m )
        float32 _reachDistance{ 6.0f };
        PROPERTY( Category = "Player", DisplayName = "Place Interval", Tooltip = "Seconds between placements while the button is held", Min = 0.0, Units = s )
        Duration _placeInterval{ Duration::fromSeconds( 0.25 ) };
        PROPERTY( Category = "Player", DisplayName = "Start Yaw" )
        Radians _startYaw{ Radians::fromRadians( 0.6f ) };
        PROPERTY( Category = "Player", DisplayName = "Start Pitch" )
        Radians _startPitch{ Radians::fromRadians( -0.2f ) };
        PROPERTY( Required, Category = "Player", DisplayName = "Body", Tooltip = "Size and movement of the body; every value is required" )
        VoxelBodySettings _bodySettings{};
        // ---- 폰 의도 이름입니다. 같은 오브젝트의 PawnComponent 스키마(_listButton, _listAnalog)에 있어야 합니다 ----
        PROPERTY( Category = "Intent", DisplayName = "Jump Button" )
        hashed_string _jumpButton{};
        PROPERTY( Category = "Intent", DisplayName = "Sprint Button" )
        hashed_string _sprintButton{};
        PROPERTY( Category = "Intent", DisplayName = "Break Button" )
        hashed_string _breakButton{};
        PROPERTY( Category = "Intent", DisplayName = "Place Button" )
        hashed_string _placeButton{};
        PROPERTY( Category = "Intent", DisplayName = "Copy Button" )
        hashed_string _copyButton{};
        PROPERTY( Category = "Intent", DisplayName = "Paste Button" )
        hashed_string _pasteButton{};
        PROPERTY( Category = "Intent", DisplayName = "Recipe Button", Tooltip = "Cycles the recipes of the targeted station" )
        hashed_string _recipeButton{};
        PROPERTY( Category = "Intent", DisplayName = "Craft Button" )
        hashed_string _craftButton{};
        PROPERTY( Category = "Intent", DisplayName = "Bag Button", Tooltip = "Swaps the next stored stack into the selected hotbar slot" )
        hashed_string _bagButton{};
        PROPERTY( Category = "Intent", DisplayName = "Mode Button", Tooltip = "Toggles creative and survival" )
        hashed_string _modeButton{};
        PROPERTY( Category = "Intent", DisplayName = "Hotbar Scroll Analog" )
        hashed_string _hotbarScrollAnalog{};
        PROPERTY( Category = "Intent", DisplayName = "Slot Buttons", Tooltip = "One button per hotbar slot" )
        vector<hashed_string> _listSlotButton{};
        // ---- 블록 이름입니다. 블록 카탈로그(*.voxelblocks.xml)의 id 입니다 ----
        PROPERTY( Category = "Blocks", DisplayName = "Water Block", Tooltip = "Block the body swims in" )
        CatalogKey<VoxelBlockDef> _waterBlock{};
        PROPERTY( Category = "Items", DisplayName = "Start Items", Tooltip = "Items in the first bag, a full stack each; the first nine are the hotbar" )
        vector<CatalogKey<ItemDef>> _listStartItem{};
        PROPERTY( Required, Category = "Items", DisplayName = "Item Catalog" )
        AssetRef<ItemCatalog> _itemCatalog{};
        PROPERTY( Required, Category = "Items", DisplayName = "Recipe Catalog" )
        AssetRef<RecipeCatalog> _recipeCatalog{};
        PROPERTY( Category = "Items", DisplayName = "Enchant Station", Tooltip = "Station name whose craft button enhances a tool" )
        hashed_string _enchantStation{};
        PROPERTY( Required, Category = "Items", DisplayName = "Need Catalog", Tooltip = "Health and hunger; an action per edible item id" )
        AssetRef<NeedCatalog> _needCatalog{};
        PROPERTY( Category = "Items", DisplayName = "Bed Station", Tooltip = "Station name of the block that skips the night on right click" )
        hashed_string _bedStation{};
        PROPERTY( Required, Category = "Items", DisplayName = "Cart Item", Tooltip = "Item that places the rail cart and comes back when it is broken" )
        CatalogKey<ItemDef> _cartItem{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Land Sound" )
        hashed_string _landSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Break Sound" )
        hashed_string _breakSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Place Sound" )
        hashed_string _placeSound;

        PROPERTY( CustomState )
        VoxelBody _body;
        PROPERTY( CustomState )
        VoxelSurvivalState _survival;
        PROPERTY( Transient )
        shared_ptr<const ItemCatalog> _pItems;
        PROPERTY( Transient )
        shared_ptr<const RecipeCatalog> _pRecipes;
        PROPERTY( Transient )
        shared_ptr<const NeedCatalog> _pNeeds;
        PROPERTY( Transient )
        Countdown _attackWait; ///< 누르고 있을 때의 때리기 간격
        PROPERTY( Transient )
        CartRequest _cartRequest{ CartRequest::None };
        PROPERTY( Transient )
        float3 _cartDrive; ///< 타고 있을 때 미는 방향. 디렉터가 읽는다
        PROPERTY( Transient )
        uint32 _pendingHit{ 0 }; ///< 틱 뒤에 때릴 몹 번호(0 이면 없다)
        PROPERTY( Transient )
        int32 _pendingHitDamage{ 0 };
        PROPERTY( Transient )
        int32 _seenMobDamage{ kResyncDamage }; ///< 마지막으로 본 몹 피해 합. 읽기 · 창작 모드 뒤에는 다시 맞춘다
        PROPERTY( Transient )
        VoxelRayHit _target;
        PROPERTY( Transient )
        vector<BlockEdit> _listPendingEdit;
        PROPERTY( Transient )
        VoxelBlueprint _blueprint; ///< 떠 둔 설계도. 클립보드라 저장하지 않는다
        PROPERTY( Transient )
        GameSoundQueue _soundQueue; ///< 재생할 소리입니다. 오디오는 게임 스레드에서 틱이 끝난 뒤 재생합니다.
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 플레이 시작 전에 받은 상태
        PROPERTY( Transient )
        IntentSlots _intentSlots;
        PROPERTY( Transient )
        AbsolutePosition _startPosition; ///< 몸을 처음 놓은 절대 자리(복셀 월드 좌표)
        PROPERTY( Transient )
        float32 _breakProgress;
        PROPERTY( Transient )
        Countdown _placeCooldown; ///< 버튼을 누르고 있을 때의 놓기 간격입니다(늦은 만큼 이어서 셉니다).
        PROPERTY( RuntimeState )
        uint32 _brokenCount{ 0 };
        PROPERTY( RuntimeState )
        uint32 _placedCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Voxel.CraftedCount", Tooltip = "Successful crafts and enhancements" )
        uint32 _craftedCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Voxel.Creative", Tooltip = "1 in creative mode" )
        bool _bCreative{ false }; // NOLINT(sw-bool-flag): 리플렉션 상태 칸 · 감시 값이 주소를 읽는다
        PROPERTY( Transient )
        uint8 _bSleepRequested : 1;
        PROPERTY( Transient )
        uint8 _bHasTarget : 1;
        PROPERTY( CustomState )
        uint8 _bBodyPlaced : 1; ///< 월드가 생성된 뒤 첫 땅에 몸을 놓았는지입니다.
        PROPERTY( Transient )
        uint8 _bFlushScheduled : 1;
        PROPERTY( Transient )
        uint8                  _bRespawnLift : 1; ///< 처음 자리로 돌아온 몸을, 그 청크가 올라오면 블록 위로 올린다
        [[maybe_unused]] uint8 _reserved     : 3;
    };
} // namespace sw
