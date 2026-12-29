/**
 * @file EditorSubsystemRegistration.h
 * @brief 에디터 서브시스템의 등록 줄(`SW_EDITOR_SUBSYSTEM`)입니다. 서브시스템의 .cpp 한 줄이 만드는 법과 모듈을 함께 적습니다. 중앙 목록 · 순서 번호가 없습니다.
 * @details 언리얼에서 에디터가 `UEditorSubsystem` 파생 클래스를 찾아 만들어 주는 것과 같다. 에디터 모듈의 줄은 셸이 범위를 세울 때(`ImGuiEditor::initializeEditorScope`),
 *          확장 모듈의 줄은 그 모듈이 올라온 뒤(`EditorExtensionHostSubsystem`) 만든다. 순서는 서브시스템이 선언한 의존이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Base/EditorSubsystem.h"

namespace sw::editor
{
    /**
     * @struct EditorSubsystemRegistration
     * @brief 에디터 서브시스템 한 종류의 등록 항목입니다. 만들기와 공개는 등록한 모듈 안에서 인스턴스화한 함수다(형식을 아는 쪽이 등록한다).
     */
    struct EditorSubsystemRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_TYPE( "subsystem" );
        /** @brief 같은 모듈의 패널 · 명령이 쓴다 — 그것들이 먼저 내려가게 나중에 뗀다. */
        static constexpr uint32 kDetachPass = 1;

        /** @brief 서브시스템 하나를 만들어 범위에 넣는 함수입니다. 다른 서브시스템을 받아야 하면 `getOrCreate` 로 받는다. */
        using Factory = void ( * )( SubsystemCollection& scope );

        const utf8* _pModuleName;                                                                         ///< 등록한 이미지의 모듈 이름(`SW_GAME_AUTO_REGISTER_MODULE`)
        Factory     _pfnFactory;                                                                          ///< 만드는 법
        void ( *_pfnAdd )( const EditorSubsystemRegistration& registration, SubsystemCollection& scope ); ///< 범위에 아직 없으면 만들어 넣고 제 형식으로 공개한다(`add`)

        /** @brief 모듈 @p moduleName 이 등록한 서브시스템을 모두 @p scope 에 넣습니다. 초기화는 부른 쪽이 한다. */
        SW_EDITOR_API static void addModuleSubsystems( SubsystemCollection& scope, string_view moduleName );

        /** @brief @p scope 의 서브시스템 @p T 입니다. 아직 넣지 않았으면 그 등록 줄로 먼저 만든다. 등록이 없으면 멈춘다. 공장이 다른 서브시스템을 받을 때 쓴다. */
        template <typename T>
        static T& getOrCreate( SubsystemCollection& scope )
        {
            const EditorSubsystemRegistration* const pRegistration = NamedEntryRegistry<EditorSubsystemRegistration>::find( T::kSubsystemName );
            if ( pRegistration != nullptr )
                pRegistration->_pfnAdd( *pRegistration, scope );
            return scope.get<T>();
        }

        /** @brief 등록 줄에 공장이 없으면 인자 없이 만드는 공장, 있으면 그 함수(갈무리 없는 람다)입니다. */
        template <typename TSubsystem>
        static constexpr Factory makeFactory()
        {
            return []( SubsystemCollection& scope )
            { (void)scope.emplaceSubsystem<TSubsystem>(); };
        }
        template <typename TSubsystem>
        static constexpr Factory makeFactory( Factory pfnFactory )
        {
            return pfnFactory;
        }

        /** @brief 형식마다 하나인 넣기입니다. 다른 공장이 받으며 먼저 만들었으면 아무것도 하지 않는다. 공개(`publish`)는 확장 모듈의 자식 범위에서 만든 것을 에디터 범위의 조회가 보게 한다. */
        template <typename TSubsystem>
        static void add( const EditorSubsystemRegistration& registration, SubsystemCollection& scope )
        {
            if ( scope.find<TSubsystem>() != nullptr )
                return;
            registration._pfnFactory( scope );
            [[maybe_unused]] const bool bPublished = scope.publish<TSubsystem>( scope.get<TSubsystem>() );
            SW_ASSERT( bPublished ); // 같은 객체의 칸에 공개 표시만 더한다
        }
    };
} // namespace sw::editor

/**
 * @brief 에디터 서브시스템을 등록합니다. 서브시스템의 .cpp 에 한 줄 둡니다(namespace `sw::editor` 안). 찾기는 `editor::EditorSubsystem::findSubsystem<T>()` 다.
 * @details 인자 없이 만들 수 없으면 둘째 인자에 공장을 적는다.
 * @code
 *     SW_EDITOR_SUBSYSTEM( EditorFocusSubsystem );
 *     SW_EDITOR_SUBSYSTEM( EditorSourceControlSubsystem, []( SubsystemCollection& scope ) { ... } );
 * @endcode
 */
#define SW_EDITOR_SUBSYSTEM( TSubsystem, ... )                                                                                                              \
    SW_EDITOR_REGISTER( ::sw::editor::EditorSubsystemRegistration, Subsystem_##TSubsystem, { TSubsystem::kSubsystemName, 0 }, SW_GAME_AUTO_REGISTER_MODULE, \
                        ::sw::editor::EditorSubsystemRegistration::makeFactory<TSubsystem>( __VA_ARGS__ ), &::sw::editor::EditorSubsystemRegistration::add<TSubsystem> )
