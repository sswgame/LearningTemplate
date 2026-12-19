#include "pch.h"

#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 두 글의 공통 접두 · 접미를 뺀 변경 구간입니다. 단계마다 문서 전체 글 두 벌을 쥐지 않는다(감사 E-13 바이트 한도). */
        struct StringChangeSpan
        {
            string _removed;
            string _added;
            uint32 _prefixLength{ 0 };
            uint32 _suffixLength{ 0 };

            /** @brief 편집 전후 글의 공통 접두 · 접미를 빼고 바뀐 가운데 부분만 남깁니다. */
            static StringChangeSpan make( string_view before, string_view after )
            {
                StringChangeSpan span{};
                const size_t     beforeSize = before.size();
                const size_t     afterSize  = after.size();
                const size_t     minSize    = ( beforeSize < afterSize ) ? beforeSize : afterSize;
                size_t           prefix     = 0;
                while ( prefix < minSize && before[prefix] == after[prefix] )
                {
                    ++prefix;
                }

                size_t suffix = 0;
                while ( true )
                {
                    const bool bSuffixMatches = suffix < ( beforeSize - prefix ) && suffix < ( afterSize - prefix ) &&
                                                before[beforeSize - 1 - suffix] == after[afterSize - 1 - suffix];
                    if ( bSuffixMatches == false )
                        break;
                    ++suffix;
                }

                span._prefixLength = static_cast<uint32>( prefix );
                span._suffixLength = static_cast<uint32>( suffix );
                span._removed      = string{ before.substr( prefix, beforeSize - prefix - suffix ) };
                span._added        = string{ after.substr( prefix, afterSize - prefix - suffix ) };
                return span;
            }

            /** @brief 지금 글 @p currentText 의 가운데를 @p middle 로 바꾼 글입니다. 앞 · 뒤 길이가 안 맞으면 지금 글 그대로다. */
            string rebuild( string_view currentText, const string& middle ) const
            {
                const size_t prefixLength = static_cast<size_t>( _prefixLength );
                const size_t suffixLength = static_cast<size_t>( _suffixLength );
                if ( currentText.size() < prefixLength + suffixLength )
                    return string{ currentText };
                string result;
                result.reserve( prefixLength + middle.size() + suffixLength );
                // `data()` 를 넘기지만 길이도 함께 넘기므로 널 종료를 기대하는 호출이 아니다. 검사기가 커스텀 string 의 (ptr, count) 오버로드를 알아보지 못한다.
                // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
                result.append( currentText.data(), prefixLength );
                result.append( middle );
                if ( suffixLength > 0 )
                    result.append( currentText.data() + ( currentText.size() - suffixLength ), suffixLength );
                return result;
            }
        };
    } // namespace

    EditorStateTextHistory::EditorStateTextHistory( CommandStack& stack, InteractionDelegate readInteraction )
        : _recorder{ stack }
        , _span{}
        , _source{}
        , _readInteraction{ std::move( readInteraction ) }
        , _editRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view label )
    { notifyEdited( label ); } ) }
    {
        SW_ASSERT( _readInteraction.isBound() );
    }

    void EditorStateTextHistory::selectSource( const EditorStateTextSource& source )
    {
        finishSpan( EditInteraction::Commit );
        _source = source;
        resetBaseline();
    }

    void EditorStateTextHistory::notifyEdited( string_view label )
    {
        if ( _source._capture.isBound() == false )
            return;
        const optional<DocumentEdit> edit = _span.notifyEdited( label, _readInteraction(), [this]()
        { return _source._capture(); } );
        _recorder.setHolding( _span.isHolding() );
        if ( edit.has_value() )
            recordEdit( *edit );
    }

    void EditorStateTextHistory::flush()
    {
        finishSpan( _readInteraction() );
    }

    void EditorStateTextHistory::finishSpan( EditInteraction interaction )
    {
        if ( interaction == EditInteraction::Continuous || _span.isHolding() == false )
            return;
        const optional<DocumentEdit> edit = _span.finish( _source._capture() );
        _recorder.setHolding( false ); // 기록 전에 닫는다. 다음 Ctrl+Z 가 이 단계를 되돌린다
        if ( edit.has_value() )
            recordEdit( *edit );
    }

    void EditorStateTextHistory::resetBaseline()
    {
        _span.resetBaseline( _source._capture.isBound() ? _source._capture() : string{} );
        _recorder.setHolding( false );
    }

    void EditorStateTextHistory::pushStep( string_view label, const Delegate<bool()>& undo, const Delegate<bool()>& redo, uint64 heldBytes )
    {
        _recorder.push( label, undo, redo, heldBytes );
    }

    void EditorStateTextHistory::clear()
    {
        _source = {};
        resetBaseline();
        _recorder.clear(); // 이 기록의 단계만 스택에서 빠진다(같은 스택의 다른 단계는 남는다)
    }

    void EditorStateTextHistory::recordEdit( const DocumentEdit& edit )
    {
        const bool bSourceBound = _source._capture.isBound() && _source._restore.isBound();
        if ( *edit._pBefore == *edit._pAfter || bSourceBound == false )
            return;
        // 바뀐 가운데만 쥔다. 단계는 스택 차례로만 실행되므로 되돌릴 때 대상의 지금 글은 이 편집 뒤의 글이다.
        // 두 단계가 한 상태를 함께 쥔다(델리게이트 둘 · 글 둘은 인라인 버퍼 40 B 에 들지 않는다).
        struct TextStep
        {
            Delegate<string()>            _capture;
            Delegate<bool( string_view )> _restore;
            StringChangeSpan              _span;
        };
        const shared_ptr<const TextStep> pStep = make_shared<const TextStep>( TextStep{ _source._capture, _source._restore, StringChangeSpan::make( *edit._pBefore, *edit._pAfter ) } );
        const uint64                     held  = static_cast<uint64>( pStep->_span._removed.size() + pStep->_span._added.size() );
        _recorder.push( edit._label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            const bool bApplied = pStep->_restore( pStep->_span.rebuild( pStep->_capture(), pStep->_span._removed ) );
            resetBaseline(); // 되돌린 뒤의 글이 다음 편집의 "전" 이다
            return bApplied;
        } ),
                        SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            const bool bApplied = pStep->_restore( pStep->_span.rebuild( pStep->_capture(), pStep->_span._added ) );
            resetBaseline();
            return bApplied;
        } ),
                        held );
    }
} // namespace sw::editor
