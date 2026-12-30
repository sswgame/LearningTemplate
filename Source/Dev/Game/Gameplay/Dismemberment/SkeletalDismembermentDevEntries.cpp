#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSkeletalDismembermentField{};
        template <>
        constexpr PrivateField<&SkeletalDismembermentComponent::_severedSurfaceChannel> kSkeletalDismembermentField<struct SeveredSurfaceChannel>{};
    } // namespace

    /**
     * @struct SkeletalDismembermentDevEntries
     * @brief `SkeletalDismembermentComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SkeletalDismembermentDevEntries final : DevEntryExtension<SkeletalDismembermentDevEntries, SkeletalDismembermentComponent>
    {
        REFLECT_BODY();

        /** @brief 잘린 영역 수입니다. */
        FUNCTION( Watch = "SkeletalDismemberment.SeveredCount", Tooltip = "Body regions severed from the target" )
        uint32 getSeveredCount() const { return static_cast<uint32>( getTarget().getSeveredRegions().size() ); }
        /** @brief 같은 오브젝트 몸 메시(`SkeletalMeshComponent`)의 LOD 단계 수(LOD 0 포함)입니다. 자른 뒤에도 원본과 같아야 한다. 몸 메시가 아직 없으면 0 입니다. */
        FUNCTION( Watch = "SkeletalDismemberment.MeshLODCount", Tooltip = "LOD levels of the target's body mesh (LOD 0 included; 0 when it has none yet); a cut keeps the count" )
        uint32 getBodyMeshLODCount() const
        {
            const SkeletalMeshComponent* pUnit = getTarget().getOwner().getComponent<SkeletalMeshComponent>();
            return pUnit != nullptr && pUnit->getMesh() != nullptr ? pUnit->getMesh()->getLODCount() : 0u;
        }
        /** @brief 영역 @p region 의 표면 상태에 오른 잘린 면 채널(`_severedSurfaceChannel`) 값입니다. 표에 없는 영역이거나 외형 표면 상태가 없으면 값이 없다. */
        FUNCTION( Watch = "SkeletalDismemberment.RegionSurfaceValue", Tooltip = "Severed surface channel value of the target's body region named key" )
        optional<float32> findRegionSurfaceValue( const hashed_string& region ) const
        {
            const optional<uint32>             regionIndex = ReflectedMethod<optional<uint32>( const hashed_string& )>::call( getTarget(), "findRegionIndex", region );
            const CharacterSurfaceState* const pSurface    = findSurfaceState();
            if ( regionIndex.has_value() == false || pSurface == nullptr )
                return nullopt;
            return pSurface->getRegionValue( *regionIndex, kSkeletalDismembermentField<SeveredSurfaceChannel>.read( getTarget() ) );
        }

    private:
        /** @brief 피를 올리는 표면 상태 — 같은 오브젝트 외형의 것입니다. 외형이 없거나 표면 상태가 꺼져 있으면 nullptr 입니다. */
        const CharacterSurfaceState* findSurfaceState() const
        {
            const CharacterAppearanceComponent* pAppearance = getTarget().getOwner().getComponent<CharacterAppearanceComponent>();
            return pAppearance != nullptr && pAppearance->surface().isActive() ? &pAppearance->surface().getState() : nullptr;
        }
    };
} // namespace sw

#include "SkeletalDismembermentDevEntries.cpp.gen.inl"
