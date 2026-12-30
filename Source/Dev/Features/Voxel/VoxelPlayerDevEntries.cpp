#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVoxelPlayerField{};
        template <>
        constexpr PrivateField<&VoxelPlayerComponent::_target> kVoxelPlayerField<struct Target>{};
        template <>
        constexpr PrivateField<&VoxelPlayerComponent::_blueprint> kVoxelPlayerField<struct Blueprint>{};
    } // namespace

    /**
     * @struct VoxelPlayerDevEntries
     * @brief `VoxelPlayerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VoxelPlayerDevEntries final : DevEntryExtension<VoxelPlayerDevEntries, VoxelPlayerComponent>
    {
        REFLECT_BODY();

        /** @brief 겨눈 블록의 작업대 id 입니다. 겨눈 것이 없거나 작업대가 아니면 빈 글입니다. */
        FUNCTION( Watch = "Voxel.TargetStation", Tooltip = "Station id of the targeted block (empty if it is not a station)" )
        string describeTargetStation() const
        {
            const VoxelBlockCatalog* const pCatalog = GameInstanceSubsystem::findSubsystem<const VoxelBlockCatalog>();
            const VoxelBlockDef* const     pTarget  = pCatalog != nullptr && ReflectedFieldRead::read<bool>( getTarget(), "_bHasTarget" ) ? pCatalog->findBlock( kVoxelPlayerField<Target>.read( getTarget() )._blockIndex ) : nullptr;
            return pTarget != nullptr ? string( pTarget->_station.c_str() ) : string{};
        }
        /** @brief 눈높이 칸의 광량(0 ~ 15)입니다. 월드가 아직 없으면 0 입니다. */
        FUNCTION( Watch = "Voxel.BodyLight", Tooltip = "Light level at the player's eye cell" )
        int32 computeBodyLight() const
        {
            const GameObjectManager* const      pManager  = getTarget().findManager();
            const VoxelGameModeComponent* const pGameMode = pManager != nullptr ? GameModeComponent::resolve<VoxelGameModeComponent>( *pManager, getTarget().getGameMode() ) : nullptr;
            if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                return 0;
            // 발은 바닥 경계보다 살짝 아래(몸의 여유 안)에 설 수 있어 발 칸에서 한 칸 올려 구하지 않는다.
            const VoxelCoord eye = VoxelCoord::fromPosition( getTarget().getBody().getEyePosition() );
            VoxelLight       light;
            light.compute( pGameMode->getWorld(), eye._x, eye._z, 1, 1, VoxelLight::computeSkyLevel( pGameMode->getHourOfDay() ) );
            return light.getLevel( eye._x, eye._y, eye._z );
        }
        /** @brief 설계도에 담긴 블록 수입니다. */
        FUNCTION( Watch = "Voxel.BlueprintCells", Tooltip = "Blocks held in the copied blueprint" )
        uint32 getBlueprintCellCount() const { return static_cast<uint32>( kVoxelPlayerField<Blueprint>.read( getTarget() ).getCells().size() ); }
        FUNCTION( Watch = "Voxel.HotbarSlot", Tooltip = "Selected hotbar slot (0-based)" )
        int32 getHotbarSlot() const { return getTarget().getSurvival().getSelectedIndex(); }
        FUNCTION( Watch = "Voxel.HeldCount", Tooltip = "Item count in the selected hotbar slot" )
        int32 getHeldCount() const { return getTarget().getSurvival().getSelectedSlot()._count; }
        FUNCTION( Watch = "Voxel.HeldDurability", Tooltip = "Remaining durability of the held tool (0 for other items)" )
        float32 getHeldDurability() const { return getTarget().getSurvival().getSelectedSlot()._durability; }
        FUNCTION( Watch = "Voxel.ToolLevel", Tooltip = "Enhance level of the held tool" )
        int32 getToolLevel() const { return getTarget().getSurvival().getSelectedSlot()._enhanceLevel; }
        FUNCTION( Watch = "Voxel.CraftQueue", Tooltip = "Jobs waiting in the furnace / brewing queue" )
        int32 getCraftQueueSize() const { return getTarget().getSurvival().getQueueSize(); }
        FUNCTION( Watch = "Voxel.Health", Tooltip = "Player health (0 to 20)" )
        float32 getHealth() const { return getTarget().getSurvival().getHealth(); }
        FUNCTION( Watch = "Voxel.Hunger", Tooltip = "Player hunger (20 is full)" )
        float32 getHunger() const { return getTarget().getSurvival().getHunger(); }
        /** @brief 몸이 땅을 딛고 있으면 true 입니다(첫 놓기 뒤 떨어져 자리를 잡았다). */
        FUNCTION( Watch = "Voxel.OnGround", Tooltip = "1 while the player body stands on ground (it has landed after being placed)" )
        bool isBodyOnGround() const { return getTarget().getBody().isOnGround(); }
        /** @brief 같은 오브젝트 폰을 쥔 조종자의 종류입니다. 폰이 없으면 값이 없다. */
        FUNCTION( Watch = "Voxel.ControllerType", Tooltip = "PawnControllerType name of who possesses the player pawn (AI is the auto play controller)" )
        optional<PawnControllerType> findControllerType() const { return ControlSystem::findControllerType( getTarget().getOwner().getComponent<PawnComponent>() ); }
    };
} // namespace sw

#include "VoxelPlayerDevEntries.cpp.gen.inl"
