#include "pch.h"

#include "Engine/Behavior/ActionRegistry.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct ActionRegistryInternal
        {
            /** @brief 글을 이름과 괄호 안으로 나눕니다. 괄호가 틀리면 false 입니다. */
            [[nodiscard]] static bool splitCall( string_view text, string_view& outName, string_view& outArguments )
            {
                const string_view trimmed      = StringUtil::trim( text );
                const size_t      openPosition = trimmed.find( '(' );
                outName                        = StringUtil::trim( trimmed.substr( 0, openPosition ) );
                outArguments                   = {};
                if ( openPosition == string_view::npos )
                    return true;
                if ( trimmed.back() != ')' )
                    return false;
                outArguments = trimmed.substr( openPosition + 1, trimmed.size() - openPosition - 2 );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( ActionEntry::getEntries, const ActionEntry, "ActionRegistry", RegistrationOrder::Insertion, true, TextCase::IgnoreCase )
} // namespace sw

namespace sw
{
    GameActionCall::GameActionCall()
        : _pEntry{ nullptr }
        , _params{}
    {
    }

    const utf8* GameActionCall::getName() const
    {
        return _pEntry != nullptr ? _pEntry->_pName : "";
    }

    vector<string_view> GameActionCall::splitCallList( string_view text )
    {
        return InstancedStructText::splitList( text, ';' );
    }

    string_view GameActionCall::getCallName( string_view text )
    {
        string_view name;
        string_view arguments;
        (void)ActionRegistryInternal::splitCall( text, name, arguments ); // 이름은 괄호가 틀려도 나온다
        return name;
    }

    expected<void> GameActionCall::tryReadProperties( string_view text, const ActionEntry*& outEntry, InstancedStruct& outParams )
    {
        outEntry  = nullptr;
        outParams = InstancedStruct{};
        string_view name;
        string_view arguments;
        if ( ActionRegistryInternal::splitCall( text, name, arguments ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a call has no closing parenthesis", text } );
        const ActionEntry* pEntry = ActionRegistry::find( name );
        if ( pEntry == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "unknown action", name }.appendDetail( " (registered: " ).appendDetail( ActionRegistry::joinNames() ).appendDetail( ")" ) );
        InstancedStruct params( *pEntry->_pParamsOps );
        expected<void>  read = InstancedStructText::read( params.getInstance(), *params.getType(), InstancedStructText::splitList( arguments, ',' ) );
        if ( read.has_value() == false )
            return read;
        outEntry  = pEntry;
        outParams = std::move( params );
        return {};
    }

    string GameActionCall::formatText( const ActionEntry& entry, const InstancedStruct& params )
    {
        const InstancedStruct                    defaults( *entry._pParamsOps );
        const string                             arguments = InstancedStructText::write( params.getInstance(), defaults.getInstance(), *params.getType() );
        StringBuilder<constant::buffer::kMax256> text;
        text.append( entry._pName );
        if ( arguments.empty() == false )
            text.appendFormat( "(%#)", arguments );
        return string( text.view() );
    }

    expected<void> GameActionCall::tryCompileText( string_view text, GameActionCall& outCall )
    {
        outCall                       = GameActionCall{};
        const uint32       generation = ActionRegistry::getRemovalGeneration(); // 찾기 전에 읽는다 — 사이에 빠지면 다음 부르기가 본다
        const ActionEntry* pEntry     = nullptr;
        InstancedStruct    params;
        expected<void>     read = tryReadProperties( text, pEntry, params );
        if ( read.has_value() == false )
            return read;
        outCall._pEntry = pEntry;
        outCall._params = RegisteredParams{ params.share(), pEntry, ActionEntry::getEntries(), generation };
        return {};
    }

    bool GameActionCall::compileText( string_view text, string_view sourceName, GameActionCall& outCall )
    {
        const expected<void> compiled = tryCompileText( text, outCall );
        if ( compiled.has_value() )
            return true;
        SW_LOG_ERROR_ID( "GameAction.Invalid", "%#: invalid action '%#': %#", sourceName, text, compiled.error() );
        return false;
    }

    GameActionCall GameActionCall::make( const ActionEntry& entry, const InstancedStruct& params )
    {
        GameActionCall call;
        call._pEntry = &entry;
        call._params = RegisteredParams{ InstancedStruct( params ).share(), &entry, ActionEntry::getEntries(), ActionRegistry::getRemovalGeneration() }; // 편집 값과 나눠 들지 않게 복사한다
        return call;
    }

    ActionResult GameActionCall::invoke( ActionContext& context ) const
    {
        if ( _pEntry == nullptr )
            return ActionResult::Failed;
        // 읽은 뒤 줄이 빠졌으면(핫 리로드) 줄이 아직 있는지 본다 — 없으면 내린 이미지를 가리킨다. 이름도 그 이미지에 있어 적지 않는다.
        if ( _params.isEntryRegistered() == false )
        {
            SW_LOG_ERROR_ID( "GameAction.Stale", "An action call compiled before its module was unloaded was invoked - compile it again after a hot reload" );
            return ActionResult::Failed;
        }
        const ActionResult         result    = _pEntry->_function( context, _params.get() );
        IActionCallObserver* const pObserver = engine::findSubsystem<IActionCallObserver>();
        if ( pObserver != nullptr )
            pObserver->onActionCalled( *_pEntry, context, result );
        return result;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_SLOT( IActionCallObserver, HostOnly );
} // namespace sw
