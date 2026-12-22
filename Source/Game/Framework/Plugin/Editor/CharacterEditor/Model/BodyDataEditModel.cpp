#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyDataEditModel.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

namespace sw::editor
{
    BodyDataEditModel::BodyDataEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _doc{}
        , _text{}
        , _diskPath{}
        , _error{}
        , _state{ stack }
        , _revision{ 0 }
        , _lastSerializeMicros{ 0 }
        , _bTextStale{ SW_FALSE }
        , _reserved{ 0 }
    {
        _state.bind( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return syncText(); } ),
                     SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const string& snapshot )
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
        (void)_state.getEditRecorder().edit( label, [this, &mutate]()
        {
            mutate();
            _bTextStale = SW_TRUE;
            ++_revision;
            return true;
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
        ++_revision;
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
        ++_revision;
    }

    XMLNode BodyDataEditModel::findElement( vector_reference<const BodyDataElementKey> path, bool bCreate ) const
    {
        XMLNode node = _doc.getRoot();
        for ( const BodyDataElementKey& key : path )
        {
            if ( node.isValid() == false )
                return XMLNode{};
            XMLNode found = node.findChild( key._element.c_str() );
            if ( key._keyAttribute.empty() == false ) // 열쇠 속성이 없으면 첫 원소가 답이다
            {
                while ( found.isValid() && StringUtil::equals( found.getAttributeText( key._keyAttribute.c_str() ), key._keyValue ) == false )
                {
                    found = found.findNextSibling( key._element.c_str() );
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

    bool BodyDataEditModel::hasElement( vector_reference<const BodyDataElementKey> path ) const
    {
        return isOpen() && findElement( path, false ).isValid();
    }

    string BodyDataEditModel::readAttribute( vector_reference<const BodyDataElementKey> path, const utf8* pAttribute ) const
    {
        const XMLNode node = isOpen() ? findElement( path, false ) : XMLNode{};
        return node.isValid() ? string( node.getAttributeText( pAttribute ) ) : string{};
    }

    bool BodyDataEditModel::setAttribute( vector_reference<const BodyDataElementKey> path, const utf8* pAttribute, string_view value )
    {
        if ( isOpen() == false || path.empty() )
            return false;
        const XMLNode existing      = findElement( path, false );
        const bool    bHasAttribute = existing.isValid() && existing.hasAttribute( pAttribute );
        if ( bHasAttribute && StringUtil::equals( existing.getAttributeText( pAttribute ), value ) )
            return false;
        commitEdit( "Edit Body Data", [this, path, pAttribute, value]()
        { findElement( path, true ).setAttribute( pAttribute, value ); } );
        return true;
    }

    bool BodyDataEditModel::setAttributes( vector_reference<const BodyDataElementKey> path, vector_reference<const BodyDataAttribute> listAttribute )
    {
        if ( isOpen() == false || path.empty() )
            return false;
        const XMLNode existing = findElement( path, false );
        bool          bChange  = existing.isValid() == false;
        for ( const BodyDataAttribute& attribute : listAttribute )
        {
            bChange = bChange || existing.hasAttribute( attribute._pName ) == false || StringUtil::equals( existing.getAttributeText( attribute._pName ), attribute._value ) == false;
        }
        if ( bChange == false )
            return false;
        commitEdit( "Edit Body Data", [this, path, listAttribute]()
        {
            const XMLNode node = findElement( path, true );
            for ( const BodyDataAttribute& attribute : listAttribute )
            {
                node.setAttribute( attribute._pName, string_view( attribute._value ) );
            }
        } );
        return true;
    }

    bool BodyDataEditModel::ensureElement( vector_reference<const BodyDataElementKey> path )
    {
        const bool bValidPath = isOpen() && path.empty() == false;
        if ( bValidPath == false || findElement( path, false ).isValid() )
            return false;
        commitEdit( "Add Body Data Element", [this, path]()
        { (void)findElement( path, true ); } );
        return true;
    }

    bool BodyDataEditModel::reparse( const string& text )
    {
        if ( _doc.parseKeepingComments( text, _diskPath.str() ) == false )
        {
            _error = _doc.getLastError();
            return false;
        }
        ++_revision;
        return true;
    }
} // namespace sw::editor
