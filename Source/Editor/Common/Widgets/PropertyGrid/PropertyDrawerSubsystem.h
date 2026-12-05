/**
 * @file PropertyDrawerSubsystem.h
 * @brief 프로퍼티 타입명 → IPropertyDrawer (에디터 범위 소유)
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include "Editor/Common/EditorSubsystem.h"

namespace sw
{
    struct FunctionParameterInfo;
    struct TagID;
} // namespace sw

namespace sw::editor
{
    struct PropertyGridComponentChoice;
    struct PropertyGridMethodArgumentSlot;

    template <typename TName>
    class DeclaredNameCombo;

    class IPropertyDrawer;
    class PropertyGridViewModel;

    /** @brief 타입별 인스펙터 프로퍼티 UI 관리자 (에디터 범위 소유) */
    class PropertyDrawerSubsystem : public EditorSubsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "PropertyDrawerSubsystem";
        PropertyDrawerSubsystem();
        ~PropertyDrawerSubsystem() override;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        SubsystemInitResult initializeSubsystem() override
        {
            registerDefaults();
            return SubsystemInitResult::Succeeded;
        }
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        void                    resetToFreshEditor() override {} // 등록 줄에서 만든 그리기 표다
        span<const utf8* const> getSubsystemDependencies() const override;
        PropertyDrawerSubsystem( const PropertyDrawerSubsystem& )            = delete;
        PropertyDrawerSubsystem& operator=( const PropertyDrawerSubsystem& ) = delete;

        IPropertyDrawer* find( string_view typeName ) const;
        /** @brief `ReflectBuiltins.xxx` 의 내장 타입마다 위젯을 등록합니다(`PropertyGridWidgetFor<T>` 가 분기를 정합니다). */
        void registerDefaults();
        /** @brief 그리기 확장 등록 줄(`SW_EDITOR_PROPERTY_DRAWER`)과 맞춥니다. 세대가 같으면 바로 돌아갑니다. */
        void syncWithRegistry();

        /**
         * @brief CallInEditor 인자 필드 하나를 그 C++ 타입의 위젯으로 그립니다. 값이 바뀌었으면 true 입니다.
         * @details 타입 핸들 인자(`FunctionParameterInfo::_handleTargetTypeName`)는 프로퍼티와 같은 선택기를 그린다 — @p model 의 편집 대상 씬에서 대상 타입의
         *          컴포넌트만 고를 수 있다(`PropertyGridViewModel::collectComponentChoices`). 씬이나 대상 타입이 없으면 선택기 대신 오류 글이다(정수 입력으로 물러서지 않는다).
         *          태그 인자는 속성 칸과 같은 선언 표 콤보(`DeclaredNameCombo`)로 고른다(글로 치지 않는다).
         * @param inoutListChoice 선택기 콤보가 열린 프레임에만 채우는 선택지 버퍼입니다. 부르는 그리드가 든다.
         * @param inoutTagCombo 태그 인자의 콤보입니다. 부르는 그리드가 든다.
         */
        static bool drawMethodArgumentSlot( const utf8* pLabel, PropertyGridMethodArgumentSlot& slot, const FunctionParameterInfo& parameter, const PropertyGridViewModel& model,
                                            vector<PropertyGridComponentChoice>& inoutListChoice, DeclaredNameCombo<TagID>& inoutTagCombo );

    private:
        /** @brief 내장 표(`ReflectBuiltins.xxx`)의 위젯을 모두 겁니다(빈 표에 한 번). */
        void registerBuiltins();

    private:
        RegistrationList<IPropertyDrawer> _registry;               ///< 프로퍼티 타입 이름 → 위젯(목록이 소유). 내장은 구독 없는 값, 확장은 구독 있는 값(풀리면 가렸던 내장으로 돌아간다)
        vector<Subscription>              _listDrawerSubscription; ///< 지금 걸려 있는 그리기 확장의 등록(`_registry` 뒤 — 먼저 사라진다)
        uint32                            _syncedGeneration;       ///< 마지막으로 맞춘 등록 세대
    };
} // namespace sw::editor
