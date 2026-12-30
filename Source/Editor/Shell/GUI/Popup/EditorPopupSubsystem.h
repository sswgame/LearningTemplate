/**
 * @file EditorPopupSubsystem.h
 * @brief 에디터 팝업 · 모달 대화 상자를 등록하고 관리합니다(에디터 범위 소유).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Shell/GUI/EditorPopup.h"

namespace sw::editor
{
    struct EditorPopupRegistration;

    /**
     * @struct EditorPopupRegistration
     * @brief 팝업 한 종류의 등록 줄입니다. 팝업의 .cpp 가 한 줄 둡니다. id 는 팝업의 `kPopupID` 이고, 순서가 작을수록 먼저 그린다(뒤의 것이 위에 그려진다).
     * @code SW_EDITOR_REGISTER( EditorPopupRegistration, QuickSearchPopup, { QuickSearchPopup::kPopupID, 100 }, &EditorExtensionRegistration::makeExtension<QuickSearchPopup> ); @endcode
     */
    struct EditorPopupRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_TYPE( "popup" );

        unique_ptr<EditorPopup> ( *_pCreate )();
    };

    /**
     * @class EditorPopupSubsystem
     * @brief 에디터 팝업 인스턴스를 한곳에서 등록하고 관리합니다(에디터 범위 소유).
     */
    class EditorPopupSubsystem : public EditorSubsystem
    {
    public:
        EditorPopupSubsystem()           = default;
        ~EditorPopupSubsystem() override = default;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        SubsystemInitResult initializeSubsystem() override
        {
            registerDefaultPopups();
            return SubsystemInitResult::Succeeded;
        }
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorPopupSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override
        {
            clear();
            registerDefaultPopups();
        }

        template <typename TPopup>
        TPopup* findPopup( string_view id )
        {
            return static_cast<TPopup*>( findPopup( id ) );
        }

        void closePopup( string_view id );
        bool isPopupOpen( string_view id ) const;

        void drawOpenPopups();
        /** @brief 등록 목록과 맞춥니다. 새 줄은 만들고(같은 ID 가 이미 있으면 오류를 남기고 먼저 것을 둔다) 사라진 줄의 팝업은 지웁니다. 세대가 같으면 바로 돌아갑니다. */
        void syncWithRegistry();

    private:
        /** @brief 등록된 팝업 항목 메타데이터 */
        struct Entry
        {
            string                         _id;
            unique_ptr<EditorPopup>        _pInstance;
            const EditorPopupRegistration* _pRegistration{ nullptr }; ///< 이 인스턴스를 만든 등록 줄(팝업은 등록 줄로만 만든다)
        };

        EditorPopup* findPopup( string_view id );
        /** @brief 등록된 팝업(`EditorPopupRegistration`)을 순서대로 만들어 둡니다. 두 번째 부름부터는 등록 목록과 맞추기만 합니다. */
        void registerDefaultPopups();
        void clear();

    private:
        vector<Entry> _listPopup;
        uint32        _syncedGeneration{ constant::InvalidIndex::kUint32 }; ///< 마지막으로 맞춘 등록 세대(맞춘 적이 없으면 kUint32)
    };
} // namespace sw::editor
