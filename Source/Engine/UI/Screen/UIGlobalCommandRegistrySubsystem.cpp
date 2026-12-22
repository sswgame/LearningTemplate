#include "pch.h"

#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    UIGlobalCommandRegistrySubsystem::UIGlobalCommandRegistrySubsystem()
        : _registry{ kSubsystemName, RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
    }

    Subscription UIGlobalCommandRegistrySubsystem::registerCommand( const hashed_string& command, const UICommandDelegate& handler )
    {
        return _registry.addOverride( make_unique<UICommandDelegate>( handler ), "UI global command", command.view() );
    }

    bool UIGlobalCommandRegistrySubsystem::hasCommand( const hashed_string& command ) const
    {
        const UICommandDelegate* pHandler = _registry.findByName( command.view() );
        return pHandler != nullptr && pHandler->isBound();
    }

    void UIGlobalCommandRegistrySubsystem::updateCommandButtonVisibility( WidgetTree& tree, const hashed_string& command ) const
    {
        Widget* pButton = tree.findWidgetByName( command );
        if ( pButton != nullptr )
            pButton->setVisibility( hasCommand( command ) ? WidgetVisibility::Visible : WidgetVisibility::Collapsed );
    }

    bool UIGlobalCommandRegistrySubsystem::tryExecute( const hashed_string& command, Widget& source ) const
    {
        return tryExecuteFrom( _registry, command, source );
    }

    bool UIGlobalCommandRegistrySubsystem::tryExecuteFrom( const RegistrationList<UICommandDelegate>& registry, const hashed_string& command, Widget& source )
    {
        const UICommandDelegate* pHandler = registry.findByName( command.view() );
        if ( pHandler == nullptr || pHandler->isBound() == false )
            return false;
        // 처리 함수가 이 표를 고쳐도(명령 안에서 등록 · 해제) 돌고 있는 함수가 사라지지 않게 사본을 부른다.
        const UICommandDelegate handler = *pHandler;
        handler( command, source );
        return true;
    }

} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_SLOT( UIGlobalCommandRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( UIGlobalCommandRegistrySubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
