/**
 * @file TypedHandleTestComponent.h
 * @brief 인스펙터의 타입 컴포넌트 핸들 선택기를 화면에서 확인하는 시나리오(`editor.inspectorhandle`)가 쓰는 테스트용 컴포넌트입니다.
 *
 * @details 엔진과 키트의 컴포넌트 중에는 `TComponentHandle<T>` 를 PROPERTY 로 노출한 것이 없어서, 선택기를 그릴 프로퍼티가 이 컴포넌트에만 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class TypedHandleTestComponent
     * @brief 메시 컴포넌트 하나를 타입 핸들로 가리킵니다. 값은 인스펙터의 선택기로만 정한다.
     * @details 에디터 시나리오만 달므로 에디터 안에 둔다(커브 · 씬 참조 테스트 컴포넌트와 같은 자리). 셋을 한 컴포넌트로 합치지 않는 까닭: 칸 종류마다 시나리오가
     *          인스펙터를 찍어 견주는데(`CaptureEditorUI`), 칸이 늘면 커브 미리보기처럼 긴 칸이 다른 칸을 화면 밖으로 민다.
     */
    REFLECT()
    class TypedHandleTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        TypedHandleTestComponent()                   = default;
        virtual ~TypedHandleTestComponent() override = default;

        /** @brief CallInEditor 인자 선택기(프로퍼티와 같은 콤보) 확인용입니다 — 고른 메시 컴포넌트를 `_target` 에 넣어, 감시 값 `Editor.SelectedHandle` 이 같은 값을 읽는다. */
        FUNCTION( Category = "Probe", DisplayName = "Assign Target", CallInEditor )
        void assignTarget( const TComponentHandle<MeshComponent>& mesh ) { _target = mesh; }

        /** @brief `CallInEditor` 가 없는 메서드입니다 — 인스펙터 기본 목록에 나오지 않고 진단 보기에서만 나오는지 시나리오(`editor.inspectormethods`)가 본다. */
        FUNCTION( Category = "Probe", DisplayName = "Clear Target" )
        void clearTarget() { _target = {}; }

    private:
        PROPERTY( Category = "Probe", DisplayName = "Target Mesh", Tooltip = "Mesh component picked in the inspector" )
        TComponentHandle<MeshComponent> _target;
    };
} // namespace sw::editor
