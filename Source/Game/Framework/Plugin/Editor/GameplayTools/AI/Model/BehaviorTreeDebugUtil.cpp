#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeDebugUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/IBehaviorTreeDebugSource.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

namespace sw::editor
{
    const BehaviorTreeRunner* BehaviorTreeDebugUtil::findForFocusedSelection( string_view treePath, string& outName )
    {
        outName.clear();
        vector<BehaviorTreeDebugRunner> listDebugRunner;
        const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
        if ( pSelection == nullptr )
            return nullptr;
        const BehaviorTreeRunner* pFound = nullptr;
        // 실행기를 가진 첫 오브젝트에서 멈춘다. 결과는 pFound 에 담는다.
        (void)pSelection->findSelectedCandidate( []( const GameObject& object )
        { return object.getComponent<AIControllerComponent>() != nullptr || object.findInterface<IBehaviorTreeDebugSource>() != nullptr; },
                                                 [&]( const GameObject& object )
        {
            const AIControllerComponent* pController = object.getComponent<AIControllerComponent>();
            pFound                                   = pController != nullptr ? pController->getBehaviorTreeRunner() : nullptr;
            if ( pFound != nullptr )
                return true;

            // 컴포넌트에 안 붙은 실행기(지휘관 AI 등) — 노드 번호는 깊이 우선 번호라 창에 연 파일과 같은 트리 파일을 쥔 실행기만 맞다.
            listDebugRunner.clear();
            const IBehaviorTreeDebugSource* pSource = object.findInterface<IBehaviorTreeDebugSource>();
            if ( pSource != nullptr )
                pSource->collectBehaviorTreeRunners( listDebugRunner );
            for ( const BehaviorTreeDebugRunner& entry : listDebugRunner )
            {
                if ( entry._pRunner != nullptr && string_view( entry._treePath ) == treePath )
                {
                    outName = entry._name;
                    pFound  = entry._pRunner;
                    return true;
                }
            }
            return false;
        } );
        return pFound;
    }
} // namespace sw::editor
