/**
 * @file InspectorComponentEditModel.h
 * @brief 기본 컴포넌트 인스펙터 확장(카메라 · 트랜스폼 · 태그 · 스프라이트)의 edit model — 컴포넌트에서 값을 모으고(`gather*`) 고친 값을 넣습니다(`apply*`). ImGui 를 모릅니다.
 * @details 확장 View(`*ComponentInspector.cpp`)는 컴포넌트 헤더를 보지 않고 이 값만 그린다(`docs/agents/EditorUI.md` MVVM 계약). 확장이 받는 `Component*` 는 인스펙터 틀이 넘긴 것을 그대로 여기로 돌려준다.
 *          되돌리기 · dirty 는 인스펙터 틀이 확장 영역을 위젯 하나로 묶어 남긴다(`PropertyGridUndo::trackComponentRegion`, 바뀐 프로퍼티만). 여기서 따로 남기지 않는다(언리얼 `IDetailCustomization` 의 프로퍼티 핸들과 같은 선).
 *          등록(`EditorInspectorRegistration`)에 쓰는 형 정보도 여기서 준다(형 정보 함수가 컴포넌트 헤더를 요구한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TypeInfo;

    class Component;
    class TagContainer;
} // namespace sw

namespace sw::editor
{
    struct EditorPropertyGridTarget;
    struct GizmoToolState;

    class EditorTransaction;

    /** @brief 기본 컴포넌트 인스펙터 확장의 edit model 입니다. */
    REFLECT( DevReflect )
    struct SW_EDITOR_API InspectorComponentEditModel
    {
        REFLECT_BODY( DevReflect );
        /** @brief 카메라 투영 구역의 값입니다(값만). */
        struct CameraSectionValues
        {
            float32 _fovYDegrees{ 0.0f };
            float32 _nearPlane{ 0.0f };
            float32 _farPlane{ 0.0f };
            float32 _orthoHeight{ 0.0f };
            uint8   _bOrthographic{ SW_FALSE };
        };

        /** @brief 트랜스폼 구역의 값입니다(값만). 회전은 도로 보이고 고친다(언리얼 FRotator · 유니티 localEulerAngles). */
        struct TransformSectionValues
        {
            float3 _localPosition{};
            float3 _localRotationDegrees{};
            float3 _localScale{};
            float3 _worldPosition{}; ///< 읽기 전용
        };

        /** @brief 등록용 형 정보입니다(`EditorInspectorRegistration`). */
        static const TypeInfo* getCameraComponentType();
        static const TypeInfo* getSceneComponentType();
        static const TypeInfo* getTagComponentType();
        static const TypeInfo* getSpriteComponentType();

        /** @brief @p tags 의 비지 않은 태그 이름을 모읍니다(@p outListTag 를 비우고 채운다). 오브젝트 태그 · 태그 컴포넌트가 같이 쓴다. */
        static void collectTags( const TagContainer& tags, vector<string>& outListTag );

        // 대상 값 판 — 인스펙터 확장(View)이 부른다. 모으기는 대상(씬 · 오브젝트 id · 컴포넌트 id)을 그 프레임에 풀고 없으면 false 이고,
        // 넣기는 쓰기 요청을 게임 단계에 넘긴다(UI 프레임은 씬 메모리에 쓰지 않는다 — 실행할 때 대상이 사라졌으면 아무것도 하지 않는다).
        /**
         * @brief 대상 @p target 의 컴포넌트(읽기 전용)입니다. 오브젝트 · 컴포넌트가 없으면 nullptr 입니다. 확장 모듈의 View 가 자기 형으로 바꿔 값을 읽는다.
         * @details 쓰기 길은 `requestComponentEdit` 하나다 — 이 함수가 const 를 돌려주므로 UI 프레임에서 컴포넌트에 바로 쓰는 확장은 컴파일되지 않는다.
         */
        [[nodiscard]] static const Component* findComponent( const EditorPropertyGridTarget& target );

        /** @brief 컴포넌트 쓰기 하나입니다 — 게임 단계가 다시 찾은 컴포넌트와 그 실행의 거래 구간을 받는다(되돌리기 기록은 `PropertyGridObjectEdit::applyObjectEdit`). */
        using ComponentEditDelegate = Delegate<void( Component&, EditorTransaction& )>;
        /**
         * @brief 대상 @p target 의 컴포넌트에 할 쓰기 @p edit 를 게임 단계에 넘깁니다(`EditorCommandSubsystem::requestSceneEdit`) — 인스펙터 확장의 유일한 쓰기 길이다.
         * @details @p edit 는 값만 붙잡는다(포인터 · 참조를 붙잡으면 실행 프레임에 낡는다). 실행할 때 대상이 사라졌으면 부르지 않는다. 언리얼 `IDetailCustomization` 이
         *          프로퍼티 핸들 · 트랜잭션으로만 쓰는 것과 같은 선이다.
         */
        static void               requestComponentEdit( const EditorPropertyGridTarget& target, const ComponentEditDelegate& edit );
        [[nodiscard]] static bool gatherCamera( const EditorPropertyGridTarget& target, CameraSectionValues& outValues );
        static void               applyCamera( const EditorPropertyGridTarget& target, const CameraSectionValues& values );
        [[nodiscard]] static bool gatherTransform( const EditorPropertyGridTarget& target, TransformSectionValues& outValues );
        static void               setLocalPosition( const EditorPropertyGridTarget& target, const float3& position );
        static void               setLocalRotationDegrees( const EditorPropertyGridTarget& target, const float3& rotationDegrees );
        static void               setLocalScale( const EditorPropertyGridTarget& target, const float3& scale );
        /** @brief 태그 이름을 모읍니다(@p outListTag 를 비우고 채운다 — 대상이 없으면 빈 채로). */
        static void collectTags( const EditorPropertyGridTarget& target, vector<string>& outListTag );

        /** @brief 스프라이트 클립 도구를 엽니다(작업 공간이 다음 프레임에 연다). */
        static void openSpriteClipTool();

        /** @brief 트랜스폼 구역 툴바가 보일 워크스페이스 기즈모 도구 상태입니다. 씬 뷰 툴바와 같은 값이다. */
        [[nodiscard]] static GizmoToolState getGizmoTool();
        /** @brief 툴바에서 고른 기즈모 도구 상태를 워크스페이스에 씁니다. */
        static void setGizmoTool( const GizmoToolState& tool );

    private:
        /** @brief 카메라 컴포넌트 @p component 의 투영 값을 모읍니다. */
        FUNCTION( TestCallable )
        static void gatherComponentCamera( const Component& component, CameraSectionValues& outValues );
        /** @brief 고친 투영 값을 넣습니다(직교 높이는 직교일 때만 넣는다). */
        FUNCTION( TestCallable )
        static void applyComponentCamera( Component& component, const CameraSectionValues& values );
        /** @brief 씬 컴포넌트 @p component 의 트랜스폼 값을 모읍니다. */
        FUNCTION( TestCallable )
        static void gatherComponentTransform( const Component& component, TransformSectionValues& outValues );
        FUNCTION( TestCallable )
        static void setComponentLocalPosition( Component& component, const float3& position );
        FUNCTION( TestCallable )
        static void setComponentLocalRotationDegrees( Component& component, const float3& rotationDegrees );
    };
} // namespace sw::editor
