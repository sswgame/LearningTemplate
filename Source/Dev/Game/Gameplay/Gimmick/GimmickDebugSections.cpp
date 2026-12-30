/**
 * @file GimmickDebugSections.cpp
 * @brief 기믹의 디버그 HUD 섹션 `circuit` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Game/Gameplay/Gimmick/GimmickDebugLines.h"
#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

namespace sw
{
    namespace
    {
        constexpr int32 kGimmickSectionOrder = 220; ///< 디버그 HUD 의 섹션 차례

        /** @brief 런타임 기믹 디버거(HUD 섹션 `circuit`)입니다. 대상은 `debug.target`, 없으면 활성 씬의 첫 회로입니다. */
        void writeGimmick( DebugHUDSectionWriter& writer )
        {
            const GimmickComponent* const pCircuit = GameplayDebugTarget::findInActiveScene<GimmickComponent>( writer.getSceneIterationKey() );
            GameplayDebugTarget::addTargetLine( writer, pCircuit, "none (no gimmick in the active scene)" );
            if ( pCircuit == nullptr )
                return;
            for ( const ValidationIssue& issue : pCircuit->getIssues() )
            {
                writer.addLine( "error", issue._message );
            }
            if ( pCircuit->getCircuit().isBuilt() == false )
            {
                writer.addLine( "circuit", "not built (see the errors)" );
                return;
            }
            GimmickDebugLines::write( writer, pCircuit->getCircuit(), GameplayDebugTarget::kMaxLines );
        }
    } // namespace

    SW_DEBUG_HUD_SECTION( circuit, "circuit", "Logic circuit", kGimmickSectionOrder, DebugHUDSectionFlag::None, &writeGimmick );
} // namespace sw
