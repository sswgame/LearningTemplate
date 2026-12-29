/**
 * @file CharacterAppearanceComponentTestAccess.h
 * @brief 테스트가 `CharacterAppearanceComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

#if defined( SW_SHIPPING )
    #error "CharacterAppearanceComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CharacterAppearanceComponentTestAccess @brief `CharacterAppearanceComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CharacterAppearanceComponentTestAccess
    {
        static bool isMergedMeshAwaited( bool bHasMergedParts, bool bMeshMerged, bool bAssemblyInFlight ) { return CharacterAppearanceComponent::isMergedMeshAwaited( bHasMergedParts, bMeshMerged, bAssemblyInFlight ); }
        static bool isFitAwaited( bool bFittedPart, bool bBaked, bool bAssemblyInFlight ) { return CharacterAppearanceComponent::isFitAwaited( bFittedPart, bBaked, bAssemblyInFlight ); }
        static bool isSkinMaterial( const Material& material ) { return CharacterAppearanceComponent::isSkinMaterial( material ); }
    };
} // namespace sw
