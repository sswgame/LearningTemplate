#include "pch.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Scene/GameObjectReference.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @class EditorPropertyTestComponent
     * @brief 인스펙터 편집기 시나리오가 개발 명령 `component.add` 로 다는 테스트 컴포넌트입니다. 엔진 컴포넌트에 없는 프로퍼티 형식을 하나씩 둔다.
     * @details 타입 컴포넌트 핸들(`inspector_handle` · `inspector_methods` · `undo_coverage`), 씬 오브젝트 참조(`scene_reference`), 커브(`curve_edit`, 기본 키 둘 (0, 0) · (1, 1))다.
     *          한 줄 칸을 앞에 두어 커브 미리보기가 다른 칸을 화면 밖으로 밀지 않게 한다. 에디터 안에만 있고 "Add Component" 메뉴에 나오지 않는다.
     *          다른 파일이 이 형식을 쓰지 않아 헤더 없이 여기 둔다. 리플렉션 등록은 파일 끝의 `EditorPropertyTestComponent.cpp.gen.inl` 이 한다.
     */
    REFLECT( HideInMenu, DisplayName = "Property Test", Tooltip = "Automation: property types the inspector editor scenarios edit" )
    class EditorPropertyTestComponent : public Component
    {
    public:
        REFLECT_BODY();
        explicit EditorPropertyTestComponent( GameObject& owner );
        ~EditorPropertyTestComponent() override = default;

        EditorPropertyTestComponent( const EditorPropertyTestComponent& )            = delete;
        EditorPropertyTestComponent& operator=( const EditorPropertyTestComponent& ) = delete;

        /** @brief CallInEditor 인자 선택기(프로퍼티와 같은 콤보) 확인용입니다. 고른 메시 컴포넌트를 `_targetMesh` 에 넣어, 감시 값 `Editor.SelectedHandle` 이 같은 값을 읽는다. */
        FUNCTION( Category = "Test", DisplayName = "Assign Target", CallInEditor )
        void assignTarget( const TComponentHandle<MeshComponent>& mesh ) { _targetMesh = mesh; }

        /** @brief `CallInEditor` 가 없는 메서드입니다. 인스펙터 기본 목록에 나오지 않고 진단 보기에서만 나오는지 시나리오(`editor.inspector_methods`)가 본다. */
        FUNCTION( Category = "Test", DisplayName = "Clear Target" )
        void clearTarget() { _targetMesh = {}; }

    private:
        PROPERTY( Category = "Test", DisplayName = "Target Mesh", Tooltip = "Mesh component picked in the inspector" )
        TComponentHandle<MeshComponent> _targetMesh{};
        PROPERTY( Category = "Test", Tooltip = "Reference the scenario picks" )
        GameObjectReference _sceneReference{};
        PROPERTY( Category = "Test", Tooltip = "Curve the scenario edits" )
        FloatCurve _curve{};
    };

    EditorPropertyTestComponent::EditorPropertyTestComponent( GameObject& owner )
        : Component{ owner }
    {
        _curve.addKey( 0.0f, 0.0f );
        _curve.addKey( 1.0f, 1.0f );
    }
} // namespace sw::editor

#include "EditorPropertyTestComponent.cpp.gen.inl"
