#include "pch.h"

#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Data/Content/AssetIndex.h"

namespace sw::editor
{
    UndoAssetRef UndoAssetRef::capture( string_view assetID )
    {
        UndoAssetRef result;
        result._text = AssetIndex::makeIndexedReferenceText( assetID );
        return result;
    }

    optional<string> UndoAssetRef::resolve() const
    {
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( _text );
        if ( target.has_value() == false )
        {
            SW_LOG_WARNING_ID( "UndoAssetRef.NotResolved", "Undo/redo: the asset '%#' is %# - the step skips it", _text, target.error().message() );
            return nullopt;
        }
        return std::move( target->_path );
    }

    void UndoAssetRef::writeUndoArgument( Archive& archive ) const
    {
        UndoStep::writeUndoArgument( archive, _text );
    }

    bool UndoAssetRef::readUndoArgument( Archive& archive )
    {
        return UndoStep::readUndoArgument( archive, _text );
    }

    namespace
    {
        struct UndoStepInternal
        {
            /** @brief 처리기 줄 목록입니다(올린 순서, 이름 없음 — 같은 해시가 여러 DLL 에서 올 수 있다). 편집기 UI 스레드와 DLL 적재 · 해제(같은 스레드)만 만진다. */
            static SW_DEFINE_REGISTRATION_LIST( getHandlers, const UndoStepHandler, "UndoStepRegistry" )
        };
    } // namespace

    Subscription UndoStepRegistry::subscribe( const UndoStepHandler* pHandler )
    {
        const auto isComplete = []( const UndoStepHandler& handler )
        { return handler._functionHash != 0 && handler._invoker != nullptr; };
        if ( RegistrationUtil::validateUnnamed( pHandler, "Undo step handler", isComplete ) == false )
            return {};
        return UndoStepInternal::getHandlers().subscribe( pHandler, "Undo step handler" );
    }

    UndoStepInvoker UndoStepRegistry::find( uint64 functionHash )
    {
        for ( const UndoStepHandler* pHandler : UndoStepInternal::getHandlers().getItems() )
        {
            if ( pHandler->_functionHash == functionHash )
                return pHandler->_invoker;
        }
        return nullptr;
    }

    UndoStepOwner::UndoStepOwner()
        : _id{ reinterpret_cast<uint64>( this ) } // 살아 있는 주인끼리만 달라면 된다 — 주인이 사라지며 알려 그 id 의 명령이 먼저 빠지므로 같은 주소의 다음 주인과 섞이지 않는다
        , _released{}
    {
    }

    UndoStepOwner::~UndoStepOwner()
    {
        _released.broadcast( _id ); // 이 주인의 코드 단계를 받은 스택들이 그 명령을 뺀다
    }

    bool UndoStep::execute( UndoStepContext& context ) const
    {
        if ( _transient.isBound() )
            return _transient();
        if ( _functionHash == 0 )
            return true;
        const UndoStepInvoker invoker = UndoStepRegistry::find( _functionHash );
        if ( invoker == nullptr )
        {
            // 그 함수가 바뀌었거나 사라진 뒤의 기록이다(리로드 · 파일). 이 단계만 건너뛴다.
            SW_LOG_WARNING_ID( "UndoStep.UndoStepNoHandler", "Undo step %# has no handler in this build - skipped", _functionHash );
            return true;
        }
        Archive arguments( _arguments.data(), _arguments.size() );
        if ( invoker( arguments, context ) == false )
            SW_LOG_WARNING_ID( "UndoStep.UndoStepCouldNot", "Undo step %# could not read its arguments - skipped", _functionHash );
        return true;
    }
} // namespace sw::editor
