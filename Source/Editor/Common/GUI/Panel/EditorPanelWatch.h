/**
 * @file EditorPanelWatch.h
 * @brief 열린 에디터 패널의 게터 하나를 읽는 감시 값입니다. "열린 패널 찾기, 닫혔으면 값 없음, 게터 값" 을 매크로 하나로 둡니다.
 * @details 패널은 컴포넌트도 서브시스템도 아니라서 반사 감시(`FUNCTION( Watch )`, `ReflectedDevEntrySubsystem`)가 대상을 찾지 못하고, 패널 View 헤더는 반사 입력도 아니다.
 *          그래서 게임 탐침의 `SW_AUTOMATION_GETTER_WATCH` 와 같은 틀을 패널 쪽에 둔다. 값을 가공해야 하는 감시 값만 `SW_AUTOMATION_WATCH` 에 읽기 함수를 따로 적는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"

#include <type_traits>

namespace sw::editor
{
    /** @brief 패널 감시 값의 몸통입니다. 매크로(`SW_AUTOMATION_PANEL_WATCH`)가 씁니다. */
    struct EditorPanelWatch
    {
        /** @brief 읽기 함수 꼴 `bool ( TValue& ) const` 의 값 형식입니다. 인자 없는 게터면 void 입니다. */
        template <typename TMember>
        struct FindArgument
        {
            using Type = void;
        };
        template <typename TClass, typename TValue>
        struct FindArgument<bool ( TClass::* )( TValue& ) const>
        {
            using Type = TValue;
        };

        /** @brief 게터 값을 감시 값으로 씁니다. 열거는 이름(`setEnum`), 수 · bool 은 수입니다. */
        template <typename TValue>
        static void write( const TValue& value, AutomationWatchValue& outValue )
        {
            if constexpr ( std::is_enum_v<TValue> )
                outValue.setEnum( value );
            else
                outValue.setNumber( static_cast<float64>( value ) );
        }
        /** @brief 목록 칸은 항목 수를 씁니다. */
        template <typename TItem>
        static void write( const vector<TItem>& list, AutomationWatchValue& outValue )
        {
            outValue.setNumber( static_cast<float64>( list.size() ) );
        }

        /**
         * @brief @p TPanel 을 찾습니다. 패널이 없으면 nullptr 이고, @p bOpenOnly 면 닫힌 패널도 nullptr 입니다.
         * @details 셸이 없으면 오류 로그를 남긴다(`getWatchPanelManager`). 에디터 감시 값을 셸 없는 실행에서 읽는 것은 시나리오 결함이다(언리얼 자동화도 EditorContext 테스트를 -game 실행에서 돌리지 않는다).
         *          닫힌 패널은 시나리오가 일부러 만드는 상태라 조용히 값이 없다.
         */
        template <typename TPanel, bool bOpenOnly = true>
        [[nodiscard]] static const TPanel* findPanel()
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( TPanel::kPanelID );
            const TPanel*                       pPanel  = pPanels != nullptr ? pPanels->findPanel<TPanel>() : nullptr;
            return pPanel != nullptr && ( bOpenOnly == false || pPanel->isOpen() ) ? pPanel : nullptr;
        }

        /**
         * @brief @p TPanel 의 const 멤버 @p TGetter 를 읽습니다. 패널이 없으면 값이 없고, @p bOpenOnly 면 닫힌 패널도 값이 없습니다(`findPanel`).
         * @details @p TGetter 는 인자 없는 게터(수 · bool · 열거)이거나 `bool ( TValue& ) const` 읽기 함수(`findX` · `tryGetX`)입니다. 읽기 함수가 false 면 값이 없습니다.
         */
        template <typename TPanel, auto TGetter, bool bOpenOnly = true>
        [[nodiscard]] static bool readGetter( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const TPanel* pPanel = findPanel<TPanel, bOpenOnly>();
            if ( pPanel == nullptr )
                return false;
            using TFound = typename FindArgument<decltype( TGetter )>::Type;
            if constexpr ( std::is_void_v<TFound> )
            {
                write( ( pPanel->*TGetter )(), outValue );
            }
            else
            {
                TFound value{};
                if ( ( pPanel->*TGetter )( value ) == false )
                    return false;
                write( value, outValue );
            }
            return true;
        }

        /**
         * @brief @p TPanel 이 게시한 값 묶음(@p TValues) 의 칸 @p TField 를 읽습니다. 패널 찾기는 `readGetter` 와 같습니다.
         * @details @p TValues 는 묶음 참조를 내는 인자 없는 const 게터이거나, 값이 없을 때 nullptr 을 내는 포인터 게터입니다(nullptr 이면 값이 없다).
         */
        template <typename TPanel, auto TValues, auto TField, bool bOpenOnly = true>
        [[nodiscard]] static bool readField( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const TPanel* pPanel = findPanel<TPanel, bOpenOnly>();
            if ( pPanel == nullptr )
                return false;
            const auto& values = ( pPanel->*TValues )();
            if constexpr ( std::is_pointer_v<std::decay_t<decltype( values )>> )
            {
                if ( values == nullptr )
                    return false;
                write( values->*TField, outValue );
            }
            else
            {
                write( values.*TField, outValue );
            }
            return true;
        }
    };
} // namespace sw::editor

/**
 * @brief 열린 @p TPanel 의 const 게터 @p pGetter 를 그대로 읽는 감시 값을 등록합니다(.cpp 의 파일 범위). 인자 차례는 `SW_AUTOMATION_GETTER_WATCH` 와 같습니다.
 * @details 패널이 닫혀 있으면 값이 없다(`EditorPanelWatch::findPanel`). 등록 줄의 이름 글자는 `Scripts/verify/affected_scenarios.py` · `feature_refs` 가 읽는다.
 */
#define SW_AUTOMATION_PANEL_WATCH( id, pName, pTooltip, TPanel, pGetter, source ) SW_AUTOMATION_WATCH( id, pName, pTooltip, (&::sw::editor::EditorPanelWatch::readGetter<TPanel, pGetter>), source )

/**
 * @brief `SW_AUTOMATION_PANEL_WATCH` 와 같되 닫힌 패널도 읽습니다. 창을 닫아도 남는 값(연 문서 · 자식 프로세스 · 에디터 전역 캐시)을 읽는 감시 값이 씁니다.
 */
#define SW_AUTOMATION_ANY_PANEL_WATCH( id, pName, pTooltip, TPanel, pGetter, source ) SW_AUTOMATION_WATCH( id, pName, pTooltip, (&::sw::editor::EditorPanelWatch::readGetter<TPanel, pGetter, false>), source )

/**
 * @brief 열린 @p TPanel 이 게시한 값 묶음의 칸 하나를 읽는 감시 값을 등록합니다. @p pValues 는 묶음 게터(참조나 포인터), @p pField 는 칸 멤버 포인터입니다.
 * @code
 *     SW_AUTOMATION_PANEL_FIELD_WATCH( editorUIPreviewDirty, "Editor.UIPreviewDirty", "…", UIPreviewPanel, &UIPreviewPanel::findWatchValues, &UIPreviewWatchValues::_bDirty, Simulation );
 * @endcode
 */
#define SW_AUTOMATION_PANEL_FIELD_WATCH( id, pName, pTooltip, TPanel, pValues, pField, source ) \
    SW_AUTOMATION_WATCH( id, pName, pTooltip, (&::sw::editor::EditorPanelWatch::readField<TPanel, pValues, pField>), source )

/** @brief `SW_AUTOMATION_PANEL_FIELD_WATCH` 와 같되 닫힌 패널도 읽습니다(마지막 그리기에 게시한 값). */
#define SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( id, pName, pTooltip, TPanel, pValues, pField, source ) \
    SW_AUTOMATION_WATCH( id, pName, pTooltip, (&::sw::editor::EditorPanelWatch::readField<TPanel, pValues, pField, false>), source )
