/**
 * @file GimmickDebugSections.cpp
 * @brief 기믹의 디버그 HUD 섹션 `circuit` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/GameplayDebugTarget.h"
#include "Dev/Game/Gameplay/Gimmick/GimmickDebugLines.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Visual/Component/LightComponent.h"

#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/World/Query/WorldQuery.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 런타임 기믹 디버거(HUD 섹션 `circuit`)입니다. 대상은 `debug.target`, 없으면 활성 씬의 첫 회로입니다. */
        struct GimmickDebugSectionInternal
        {
            static constexpr int32 kSectionOrder = 220; ///< 디버그 HUD 의 섹션 차례

            static void writeGimmick( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = GameplayDebugTarget::findActiveObjectManager();
                const GimmickComponent* const  pCircuit = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<GimmickComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                if ( pCircuit == nullptr )
                {
                    writer.addLine( "target", "none (no gimmick in the active scene)" );
                    return;
                }
                writer.addLine( "target", pCircuit->getOwner() != nullptr ? string( pCircuit->getOwner()->getName().c_str() ) : string( "?" ) );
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
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( circuit, "circuit", "Logic circuit", GimmickDebugSectionInternal::kSectionOrder, DebugHUDSectionFlag::kNone, &GimmickDebugSectionInternal::writeGimmick );
} // namespace sw
