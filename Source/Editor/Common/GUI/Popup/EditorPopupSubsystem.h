/**
 * @file EditorPopupSubsystem.h
 * @brief 에디터 팝업 · 모달 대화 상자를 등록하고 관리합니다(에디터 범위 소유).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorExtensionRegistry.h"
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/GUI/EditorPopup.h"

namespace sw::editor
{

    struct EditorPopupRegistration;

    /** @brief 등록된 팝업 항목 메타데이터 */
    struct EditorPopupEntry
    {
        string                         _id;
        unique_ptr<EditorPopup>        _pInstance;
        const EditorPopupRegistration* _pRegistration{ nullptr }; ///< 이 인스턴스를 만든 등록 줄(직접 registerPopup 한 것은 nullptr)
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorPopupRegistration
     * @brief 팝업 한 종류의 등록 줄입니다. 팝업의 .cpp 가 `SW_EDITOR_POPUP` 으로 둡니다. id 는 팝업의 `kPopupID` 입니다.
     */
    struct EditorPopupRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_KIND( "popup" );

        unique_ptr<EditorPopup> ( *_pCreate )();
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 등록 줄이 가리키는 팝업 생성 함수입니다. */
    template <typename TPopup>
    unique_ptr<EditorPopup> createEditorPopup()
    {
        return make_unique<TPopup>();
    }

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
        static constexpr const utf8* kSubsystemName = "EditorPopupSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }
        void                         resetToFreshEditor() override
        {
            clear();
            registerDefaultPopups();
        }

        /** @brief 지금 에디터 범위의 팝업 관리자입니다. 에디터가 서 있을 때만 부른다. 팝업 View 가 작업 공간 헤더(`EditorSubsystems.h`) 없이 찾는 창구다(`docs/agents/EditorUI.md` MVVM). */
        [[nodiscard]] static EditorPopupSubsystem& getInEditorScope();

        /** @brief 팝업을 그 ID 로 올립니다. 같은 ID 가 이미 있으면 오류를 남기고 false 입니다(먼저 것을 둔다). */
        [[nodiscard]] bool registerPopup( unique_ptr<EditorPopup> pPopup );

        /** @brief @p TPopup 을 만들어 올립니다. 거절되면 nullptr 입니다. */
        template <typename TPopup, typename... TArgs>
        TPopup* registerPopup( TArgs&&... args )
        {
            unique_ptr<TPopup> pPopup = make_unique<TPopup>( std::forward<TArgs>( args )... );
            TPopup*            pRaw   = pPopup.get();
            return registerPopup( std::move( pPopup ) ) ? pRaw : nullptr;
        }

        EditorPopup* findPopup( string_view id );

        template <typename TPopup>
        TPopup* findPopup( string_view id )
        {
            return static_cast<TPopup*>( findPopup( id ) );
        }

        void openPopup( string_view id );
        void closePopup( string_view id );
        void togglePopup( string_view id );
        bool isPopupOpen( string_view id ) const;

        void drawOpenPopups();
        /** @brief `SW_EDITOR_POPUP` 으로 등록된 팝업을 순서대로 만들어 둡니다. 두 번째 부름부터는 등록 목록과 맞추기만 합니다. */
        void registerDefaultPopups();
        /** @brief 등록 목록과 맞춥니다. 새 줄은 만들고 사라진 줄의 팝업은 지웁니다. 세대가 같으면 바로 돌아갑니다. */
        void syncWithRegistry();
        void clear();

    private:
        vector<EditorPopupEntry> _listPopup;
        uint32                   _syncedGeneration{ constant::invalid_index::kUint32 }; ///< 마지막으로 맞춘 등록 세대(맞춘 적이 없으면 kUint32)
    };
} // namespace sw::editor

/**
 * @brief 팝업 종류를 그 팝업의 .cpp 에서 등록합니다. 예: `SW_EDITOR_POPUP( QuickLauncherPopup, 100 );`
 * @param TPopup 기본 생성자와 `static constexpr const utf8* kPopupID` 가 있는 `EditorPopup` 구현
 * @param order  그리기 순서(작을수록 먼저 — 뒤의 것이 위에 그려집니다)
 */
#define SW_EDITOR_POPUP( TPopup, order ) \
    SW_EDITOR_REGISTER( ::sw::editor::EditorPopupRegistration, Popup_##TPopup, { TPopup::kPopupID, order }, &::sw::editor::createEditorPopup<TPopup> )
