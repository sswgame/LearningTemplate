#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyDataEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

namespace sw::editor
{
    BodyDataEditModel::BodyDataEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _doc{}
        , _text{}
        , _diskPath{}
        , _error{}
        , _state{ stack }
        , _lastSerializeMicros{ 0 }
        , _bTextStale{ SW_FALSE }
        , _reserved{ 0 }
    {
        _state.bind( SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        { return syncText(); } ),
                     SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& snapshot )
        {
            (void)syncText(); // 실패하면 이 글로 되돌아간다 — 다시 읽기 전에 지금 문서를 굳힌다
            // 스스로 쓴 글이라 드물다. 읽지 못하면 지금 글로 다시 읽어 문서와 글을 맞추고 거절한다(이유는 `_error`).
            if ( reparse( snapshot ) == false )
            {
                (void)reparse( _text );
                return false;
            }
            _text = snapshot;
            return true;
        } ),
                     std::move( readInteraction ) );
    }

    template <typename TMutate>
    void BodyDataEditModel::commitEdit( string_view label, TMutate&& mutate )
    {
        _state.getEditRecorder().edit( label, [this, &mutate]
        {
            mutate();
            _bTextStale = SW_TRUE;
        } );
    }

    const string& BodyDataEditModel::syncText()
    {
        if ( _bTextStale == SW_FALSE )
            return _text;
        const MonotonicNanoseconds start = MonotonicClock::now();
        _text                            = _doc.saveToString(); // 글 전체를 다시 쓴다 — 그 시간을 감시 값으로 둔다
        _lastSerializeMicros             = static_cast<uint32>( ( MonotonicClock::now() - start ).toMicroseconds() );
        _bTextStale                      = SW_FALSE;
        return _text;
    }

    bool BodyDataEditModel::openText( string_view text, const DiskPath& diskPath )
    {
        if ( _doc.parseKeepingComments( text, diskPath.str() ) == false )
        {
            _error = _doc.getLastError();
            close();
            return false;
        }
        _bTextStale = SW_TRUE; // 저장 모양으로 맞춘 글이 기준이다 — 읽기만 해서는 미저장이 아니다
        (void)syncText();
        _diskPath = diskPath;
        _error.clear();
        _state.reset( _text );
        return true;
    }

    bool BodyDataEditModel::openFile( const DiskPath& diskPath )
    {
        const bool bSameFileOpen = isOpen() && _diskPath == diskPath;
        if ( bSameFileOpen && isUnsaved() == false )
            return true;
        string text;
        if ( FileUtil::readTextFile( diskPath, text ).has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> error;
            error.appendFormat( "%#: cannot read the file", diskPath.str() );
            _error = error.toString();
            close();
            return false;
        }
        return openText( text, diskPath );
    }

    bool BodyDataEditModel::save( AssetWriter& writer )
    {
        if ( isOpen() == false || _diskPath.empty() )
            return false;
        if ( writer.writeText( _diskPath, syncText() ) != AssetWriteResult::Written )
        {
            StringBuilder<constant::buffer::kMax512> error;
            error.appendFormat( "%#: cannot write the file", _diskPath.str() );
            _error = error.toString();
            return false;
        }
        _state.markSaved( _text );
        _error.clear();
        return true;
    }

    bool BodyDataEditModel::revertToSaved()
    {
        if ( isUnsaved() == false )
            return true;
        // `openText` 가 `_state` · `_diskPath` 를 다시 쓰므로 사본을 넘긴다.
        const string   saved    = _state.getSaved();
        const DiskPath diskPath = _diskPath;
        return openText( saved, diskPath );
    }

    void BodyDataEditModel::close()
    {
        _doc.clear();
        _text.clear();
        _bTextStale = SW_FALSE;
        _diskPath   = {};
        _state.reset( string{} );
    }

    XMLNode BodyDataEditModel::findElement( vector_reference<const ElementKey> listKey, bool bCreate ) const
    {
        XMLNode node = _doc.getRoot();
        for ( const ElementKey& key : listKey )
        {
            if ( node.isValid() == false )
                return XMLNode{};
            XMLNode found{};
            for ( const XMLNode candidate : node.children( key._element.c_str() ) )
            {
                // 열쇠 속성이 없으면 첫 원소가 답이다
                if ( key._keyAttribute.empty() || StringUtil::equals( candidate.getAttributeText( key._keyAttribute.c_str() ), key._keyValue ) )
                {
                    found = candidate;
                    break;
                }
            }
            if ( found.isValid() == false && bCreate )
            {
                found = node.appendChild( key._element.c_str() );
                if ( key._keyAttribute.empty() == false )
                    found.setAttribute( key._keyAttribute.c_str(), string_view( key._keyValue ) );
            }
            node = found;
        }
        return node;
    }

    bool BodyDataEditModel::hasElement( vector_reference<const ElementKey> listKey ) const
    {
        return isOpen() && findElement( listKey, false ).isValid();
    }

    string BodyDataEditModel::readAttribute( vector_reference<const ElementKey> listKey, const utf8* pAttribute ) const
    {
        const XMLNode node = isOpen() ? findElement( listKey, false ) : XMLNode{};
        return node.isValid() ? string( node.getAttributeText( pAttribute ) ) : string{};
    }

    bool BodyDataEditModel::setAttribute( vector_reference<const ElementKey> listKey, const utf8* pAttribute, string_view value )
    {
        if ( isOpen() == false || listKey.empty() )
            return false;
        const XMLNode existing      = findElement( listKey, false );
        const bool    bHasAttribute = existing.isValid() && existing.hasAttribute( pAttribute );
        if ( bHasAttribute && StringUtil::equals( existing.getAttributeText( pAttribute ), value ) )
            return false;
        commitEdit( "Edit Body Data", [this, listKey, pAttribute, value]
        { findElement( listKey, true ).setAttribute( pAttribute, value ); } );
        return true;
    }

    bool BodyDataEditModel::setAttributes( vector_reference<const ElementKey> listKey, vector_reference<const Attribute> listAttribute )
    {
        if ( isOpen() == false || listKey.empty() )
            return false;
        const XMLNode existing = findElement( listKey, false );
        bool          bChange  = existing.isValid() == false;
        for ( const Attribute& attribute : listAttribute )
        {
            bChange = bChange || existing.hasAttribute( attribute._pName ) == false || StringUtil::equals( existing.getAttributeText( attribute._pName ), attribute._value ) == false;
        }
        if ( bChange == false )
            return false;
        commitEdit( "Edit Body Data", [this, listKey, listAttribute]
        {
            const XMLNode node = findElement( listKey, true );
            for ( const Attribute& attribute : listAttribute )
            {
                node.setAttribute( attribute._pName, string_view( attribute._value ) );
            }
        } );
        return true;
    }

    bool BodyDataEditModel::ensureElement( vector_reference<const ElementKey> listKey )
    {
        const bool bValidPath = isOpen() && listKey.empty() == false;
        if ( bValidPath == false || findElement( listKey, false ).isValid() )
            return false;
        commitEdit( "Add Body Data Element", [this, listKey]
        { (void)findElement( listKey, true ); } );
        return true;
    }

    bool BodyDataEditModel::reparse( const string& text )
    {
        if ( _doc.parseKeepingComments( text, _diskPath.str() ) == false )
        {
            _error = _doc.getLastError();
            return false;
        }
        return true;
    }
} // namespace sw::editor
