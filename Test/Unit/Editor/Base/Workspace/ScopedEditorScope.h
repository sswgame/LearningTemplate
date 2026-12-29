/**
 * @file ScopedEditorScope.h
 * @brief 에디터 셸 없이 도는 테스트가 자기 범위를 잠시 "지금 에디터 범위" 로 거는 가드입니다(소멸자가 앞 범위로 되돌린다).
 */
#pragma once
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw::editor
{
    class ScopedEditorScope : public ScopedSubsystemCollection
    {
    public:
        explicit ScopedEditorScope( SubsystemCollection& scope )
            : ScopedSubsystemCollection{ scope, EditorSubsystem::findEditorScope(), &EditorSubsystem::setEditorScope }
        {
        }
    };
} // namespace sw::editor
