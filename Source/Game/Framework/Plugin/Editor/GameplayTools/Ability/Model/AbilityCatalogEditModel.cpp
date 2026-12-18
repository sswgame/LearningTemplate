#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Ability/Model/AbilityCatalogEditModel.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

namespace sw::editor
{
    namespace
    {
        struct AbilityCatalogEditModelInternal
        {
            /** @brief 종류마다 원소 이름 · 이름 칸입니다(`AbilityCatalog::loadRoot` 가 읽는 이름). */
            static constexpr auto kArrElementName   = makeKeyedEnumTable<AbilityEntryKind, const utf8*>( {
                {      AbilityEntryKind::Effect,       "AbilityEffect"},
                {     AbilityEntryKind::Ability,             "Ability"},
                {  AbilityEntryKind::AbilitySet,          "AbilitySet"},
                {AbilityEntryKind::Presentation, "AbilityPresentation"},
            } );
            static constexpr auto kArrNameAttribute = makeKeyedEnumTable<AbilityEntryKind, const utf8*>( {
                {      AbilityEntryKind::Effect,  "id"},
                {     AbilityEntryKind::Ability,  "id"},
                {  AbilityEntryKind::AbilitySet,  "id"},
                {AbilityEntryKind::Presentation, "tag"},
            } );

            static const utf8* getNameAttribute( AbilityEntryKind kind ) { return kArrNameAttribute[kind]; }

            /** @brief 원소의 속성 값입니다. 없으면 nullptr 입니다. */
            static const string* findAttribute( const CatalogXMLElement& element, string_view name )
            {
                const optional<uint32> index = element.findAttribute( name );
                return index.has_value() ? &element._listAttribute[*index]._value : nullptr;
            }

            /** @brief @p tag 가 @p presentationTag 이거나 그 자손이면(`A.B` 는 `A` 의 자손) true 입니다. 큐는 가장 가까운 조상 태그의 연출로 간다. */
            static bool isTagOrDescendant( string_view tag, string_view presentationTag )
            {
                if ( tag.size() < presentationTag.size() || tag.substr( 0, presentationTag.size() ) != presentationTag )
                    return false;
                return tag.size() == presentationTag.size() || tag[presentationTag.size()] == '.';
            }
        };
    } // namespace

    AbilityCatalogReference::AbilityCatalogReference()
        : _attribute{}
        , _label{}
        , _targetID{}
        , _from{ constant::invalid_index::kInt32 }
        , _element{ constant::invalid_index::kInt32 }
        , _target{}
        , _targetKind{ AbilityEntryKind::Effect }
        , _bRequired{ SW_FALSE }
        , _bInherited{ SW_FALSE }
    {
    }

    AbilityCatalogEditModel::AbilityCatalogEditModel( CommandStack& stack )
        : _document{ stack }
        , _listEntry{}
        , _listReference{}
        , _listIssue{}
    {
        _document.registerUndoApplied( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
        { rebuild(); } ) ); // Ctrl+Z · History 창 · 단추 어느 입구로 되돌려도 항목 표가 원문을 따라간다
    }

    bool AbilityCatalogEditModel::isDocumentPath( string_view assetPath )
    {
        // 문서가 스스로 밝히는 형식(루트 원소)으로 가른다. 팩 선언으로 가르면 일부러 깨 둔 테스트 카탈로그가 게임 데이터로 검사 · 쿠킹된다.
        string      text;
        XMLDocument document;
        return XMLDocument::isDocumentPath( assetPath ) && AssetIO::readTextAsset( AssetID( assetPath ), text ) && document.parse( text, assetPath ) &&
               document.getRoot( AbilityCatalog::kXMLRootName ).isValid();
    }

    bool AbilityCatalogEditModel::load( string_view text, DataInheritanceSource* pInheritanceSource )
    {
        _document.setInheritanceSource( pInheritanceSource );
        const bool bLoaded = _document.load( text );
        rebuild();
        return bLoaded;
    }

    ToolAssetLoadResult AbilityCatalogEditModel::readDocument( string_view path, string& outStaged, string& outStatus ) const
    {
        const optional<DiskPath> diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( path );
        if ( diskPath.has_value() == false || FileUtil::readTextFile( *diskPath, outStaged ).has_value() == false )
        {
            outStatus = SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogReadFailed", TextArgumentList().addText( "path", path ) );
            return ToolAssetLoadResult::Malformed;
        }
        return ToolAssetLoadResult::Loaded;
    }

    void AbilityCatalogEditModel::applyDocument( string_view path, string&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        // 잘 짜이지 않은 글도 열린 문서다 — 원문 오류를 보이고 저장은 패널이 막는다. 상속 해석은 앞서 건 곳 그대로다.
        const bool bParsed = _document.load( staged );
        _status            = bParsed ? SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogOpened", TextArgumentList().addText( "path", path ) )
                                     : SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogNotWellFormed", TextArgumentList().addText( "path", path ).addText( "reason", _document.getError() ) );
        rebuild();
    }

    const utf8* AbilityCatalogEditModel::getElementName( AbilityEntryKind kind )
    {
        return kind == AbilityEntryKind::Count ? "" : AbilityCatalogEditModelInternal::kArrElementName[kind];
    }

    void AbilityCatalogEditModel::rebuild()
    {
        _listEntry.clear();
        _listReference.clear();
        _listIssue.clear();
        if ( _document.isParsed() == false )
            return;
        collectEntries();
        collectReferences();
        collectIssues();
    }

    void AbilityCatalogEditModel::collectEntries()
    {
        const CatalogXMLText& parsed = _document.getParsed();
        for ( const int32 element : parsed.getRowIndices() )
        {
            const CatalogXMLElement& row = parsed.getElement( element );
            for ( const AbilityEntryKind kind : EnumRange<AbilityEntryKind>{} )
            {
                if ( row._name != AbilityCatalogEditModelInternal::kArrElementName[kind] )
                    continue;
                const string* pName = AbilityCatalogEditModelInternal::findAttribute( row, AbilityCatalogEditModelInternal::getNameAttribute( kind ) );
                _listEntry.push_back( AbilityCatalogEntry{ pName != nullptr ? *pName : string{}, element, kind } );
            }
        }
    }

    bool AbilityCatalogEditModel::findValue( int32 element, string_view attribute, string& outValue, bool& outInherited ) const
    {
        const string* pOwn = _document.findCellValue( element, attribute );
        outInherited       = false;
        if ( pOwn != nullptr )
        {
            outValue = *pOwn;
            return true;
        }
        const utf8* pInherited = _document.findInheritedValue( element, attribute );
        if ( pInherited == nullptr )
            return false;
        outValue     = pInherited;
        outInherited = true;
        return true;
    }

    void AbilityCatalogEditModel::addReference( int32 from, int32 element, string_view attribute, string_view label, AbilityEntryKind targetKind, bool bRequired )
    {
        string value;
        bool   bInherited = false;
        // 빈 값(`cost=""`)은 "없음" 을 적은 것이다 — 부모의 값을 지운다. 참조가 아니다.
        if ( findValue( element, attribute, value, bInherited ) == false || value.empty() )
            return;
        AbilityCatalogReference reference;
        reference._attribute  = string( attribute );
        reference._label      = string( label );
        reference._targetID   = value;
        reference._from       = from;
        reference._element    = element;
        reference._target     = findEntry( targetKind, value );
        reference._targetKind = targetKind;
        reference._bRequired  = bRequired ? SW_TRUE : SW_FALSE;
        reference._bInherited = bInherited ? SW_TRUE : SW_FALSE;
        _listReference.push_back( reference );
    }

    void AbilityCatalogEditModel::collectReferences()
    {
        const CatalogXMLText& parsed = _document.getParsed();
        for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            const AbilityCatalogEntry& entry = _listEntry[static_cast<size_t>( entryIndex )];
            const CatalogXMLElement&   row   = parsed.getElement( entry._element );
            // `_base` 는 같은 종류의 부모 항목이다(항목 상속).
            if ( AbilityCatalogEditModelInternal::findAttribute( row, DataInheritance::kBaseAttribute ) != nullptr )
                addReference( entryIndex, entry._element, DataInheritance::kBaseAttribute, "base", entry._kind, true );
            if ( entry._kind == AbilityEntryKind::Ability )
            {
                addReference( entryIndex, entry._element, "cost", "cost", AbilityEntryKind::Effect, true );
                addReference( entryIndex, entry._element, "cooldown", "cooldown", AbilityEntryKind::Effect, true );
            }
            for ( const int32 child : row._listChild )
            {
                const CatalogXMLElement& childElement = parsed.getElement( child );
                if ( entry._kind == AbilityEntryKind::AbilitySet && childElement._name == "Ability" )
                {
                    addReference( entryIndex, child, "id", "set ability", AbilityEntryKind::Ability, true );
                }
                else if ( entry._kind == AbilityEntryKind::AbilitySet && childElement._name == "Effect" )
                {
                    addReference( entryIndex, child, "id", "set effect", AbilityEntryKind::Effect, true );
                }
                else if ( entry._kind == AbilityEntryKind::Ability && childElement._name == "Param" )
                {
                    // 클래스가 이름으로 읽는 값이다 — 이펙트 id 와 같을 때만 연결로 둔다(문제로 세지 않는다).
                    const string* pText = AbilityCatalogEditModelInternal::findAttribute( childElement, "text" );
                    const string* pName = AbilityCatalogEditModelInternal::findAttribute( childElement, "name" );
                    if ( pText != nullptr && findEntry( AbilityEntryKind::Effect, *pText ).has_value() )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "param %#", pName != nullptr ? *pName : string{} );
                        addReference( entryIndex, child, "text", string( textBuilder.view() ), AbilityEntryKind::Effect, false );
                    }
                }
                else if ( entry._kind == AbilityEntryKind::Effect && childElement._name == "Cue" )
                {
                    const size_t countBefore = _listReference.size();
                    addReference( entryIndex, child, "tag", "cue", AbilityEntryKind::Presentation, false );
                    if ( _listReference.size() == countBefore )
                        continue; // 빈 태그
                    // 큐는 가장 가까운 조상 태그의 연출로 간다(`AbilityCatalog::findCue`) — 가장 긴 접두 태그를 고른다.
                    AbilityCatalogReference& cue        = _listReference.back();
                    size_t                   bestLength = 0;
                    for ( int32 candidate = 0; candidate < static_cast<int32>( _listEntry.size() ); ++candidate )
                    {
                        const AbilityCatalogEntry& presentation = _listEntry[static_cast<size_t>( candidate )];
                        const bool                 bMatches     = presentation._kind == AbilityEntryKind::Presentation && AbilityCatalogEditModelInternal::isTagOrDescendant( cue._targetID, presentation._id );
                        if ( bMatches && presentation._id.size() > bestLength )
                        {
                            bestLength  = presentation._id.size();
                            cue._target = candidate;
                        }
                    }
                }
            }
        }
    }

    void AbilityCatalogEditModel::collectIssues()
    {
        for ( const AbilityCatalogReference& reference : _listReference )
        {
            if ( reference._bRequired == SW_FALSE || reference._target.has_value() )
                continue;
            const AbilityCatalogEntry&               from = _listEntry[static_cast<size_t>( reference._from )];
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%# '%#' %# '%#' is not an %# in this file", getElementName( from._kind ), from._id, reference._label, reference._targetID,
                                      getElementName( reference._targetKind ) );
            _listIssue.push_back( AbilityCatalogIssue{ string( textBuilder.view() ),
                                                       reference._from } );
        }
        // 같은 종류의 id 가 둘이면 뒤의 것이 앞의 것을 덮는다 — 실수로 보이게 둘째부터 알린다.
        for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            const AbilityCatalogEntry& entry = _listEntry[static_cast<size_t>( entryIndex )];
            if ( entry._id.empty() )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# has no %#", getElementName( entry._kind ), AbilityCatalogEditModelInternal::getNameAttribute( entry._kind ) );
                _listIssue.push_back( AbilityCatalogIssue{ string( textBuilder.view() ), entryIndex } );
                continue;
            }
            if ( findEntry( entry._kind, entry._id ) != entryIndex )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# '%#' is listed twice", getElementName( entry._kind ), entry._id );
                _listIssue.push_back( AbilityCatalogIssue{ string( textBuilder.view() ), entryIndex } );
            }
        }
    }

    optional<int32> AbilityCatalogEditModel::findEntry( AbilityEntryKind kind, string_view id ) const
    {
        for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            const AbilityCatalogEntry& entry = _listEntry[static_cast<size_t>( entryIndex )];
            if ( entry._kind == kind && string_view( entry._id ) == id )
                return entryIndex;
        }
        return nullopt;
    }

    void AbilityCatalogEditModel::collectReferencesFrom( int32 entry, vector<int32>& outListReference ) const
    {
        outListReference.clear();
        for ( int32 referenceIndex = 0; referenceIndex < static_cast<int32>( _listReference.size() ); ++referenceIndex )
        {
            if ( _listReference[static_cast<size_t>( referenceIndex )]._from == entry )
                outListReference.push_back( referenceIndex );
        }
    }

    void AbilityCatalogEditModel::collectReferencesTo( int32 entry, vector<int32>& outListReference ) const
    {
        outListReference.clear();
        for ( int32 referenceIndex = 0; referenceIndex < static_cast<int32>( _listReference.size() ); ++referenceIndex )
        {
            if ( _listReference[static_cast<size_t>( referenceIndex )]._target == entry )
                outListReference.push_back( referenceIndex );
        }
    }

    void AbilityCatalogEditModel::collectIDs( AbilityEntryKind kind, vector<string>& outListID ) const
    {
        outListID.clear();
        for ( const AbilityCatalogEntry& entry : _listEntry )
        {
            if ( entry._kind == kind && entry._id.empty() == false )
                outListID.push_back( entry._id );
        }
    }

    bool AbilityCatalogEditModel::setReference( int32 reference, string_view targetID )
    {
        if ( reference < 0 || reference >= static_cast<int32>( _listReference.size() ) )
            return false;
        const AbilityCatalogReference& target = _listReference[static_cast<size_t>( reference )];
        if ( string_view( target._targetID ) == targetID )
            return false;
        const bool bSet = _document.setCell( target._element, target._attribute, targetID );
        rebuild();
        return bSet;
    }

    bool AbilityCatalogEditModel::setAbilityEffectSlot( int32 entry, string_view attribute, string_view effectID )
    {
        const bool bAbility    = 0 <= entry && entry < static_cast<int32>( _listEntry.size() ) && _listEntry[static_cast<size_t>( entry )]._kind == AbilityEntryKind::Ability;
        const bool bEffectSlot = attribute == "cost" || attribute == "cooldown";
        if ( bAbility == false || bEffectSlot == false )
            return false;
        const bool bSet = _document.setCell( _listEntry[static_cast<size_t>( entry )]._element, attribute, effectID );
        rebuild();
        return bSet;
    }

    bool AbilityCatalogEditModel::addSetMember( int32 entry, AbilityEntryKind memberKind, string_view id )
    {
        const bool bSet         = 0 <= entry && entry < static_cast<int32>( _listEntry.size() ) && _listEntry[static_cast<size_t>( entry )]._kind == AbilityEntryKind::AbilitySet;
        const bool bMember      = memberKind == AbilityEntryKind::Ability || memberKind == AbilityEntryKind::Effect;
        const bool bValidMember = bSet && bMember && id.empty() == false;
        if ( bValidMember == false )
            return false;
        const bool bAdded = _document.addChild( _listEntry[static_cast<size_t>( entry )]._element, memberKind == AbilityEntryKind::Ability ? "Ability" : "Effect",
                                                {
                                                    CatalogXMLNewAttribute{ "id", string( id ) }
        } );
        rebuild();
        return bAdded;
    }

    expected<int32> AbilityCatalogEditModel::addEntry( AbilityEntryKind kind )
    {
        if ( kind == AbilityEntryKind::Count || _document.addRow( getElementName( kind ) ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the catalog document did not take a new row" } );
        rebuild();
        // 새 행은 그 종류 표의 끝이다.
        for ( int32 entryIndex = static_cast<int32>( _listEntry.size() ) - 1; entryIndex >= 0; --entryIndex )
        {
            if ( _listEntry[static_cast<size_t>( entryIndex )]._kind == kind )
                return entryIndex;
        }
        return unexpected( Error{ ErrorKind::NotFound, "the new row is not in the rebuilt entry list" } );
    }

    optional<int32> AbilityCatalogEditModel::duplicateEntry( int32 entry )
    {
        if ( entry < 0 || entry >= static_cast<int32>( _listEntry.size() ) )
            return nullopt;
        const AbilityCatalogEntry source = _listEntry[static_cast<size_t>( entry )];
        if ( _document.duplicateRow( source._element ) == false )
            return nullopt;
        rebuild();
        // 복사본은 바로 다음 형제다(`CatalogXMLText::duplicateElement`).
        for ( int32 entryIndex = 0; entryIndex + 1 < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            if ( _listEntry[static_cast<size_t>( entryIndex )]._element == source._element )
                return entryIndex + 1;
        }
        return nullopt;
    }

    bool AbilityCatalogEditModel::removeEntry( int32 entry )
    {
        if ( entry < 0 || entry >= static_cast<int32>( _listEntry.size() ) )
            return false;
        for ( const AbilityCatalogReference& reference : _listReference )
        {
            if ( reference._target == entry && reference._bRequired == SW_TRUE )
            {
                const AbilityCatalogEntry&               user = _listEntry[static_cast<size_t>( reference._from )];
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "'%#' is used by %# '%#' (%#) - change that first", _listEntry[static_cast<size_t>( entry )]._id, getElementName( user._kind ), user._id,
                                          reference._label );
                _document.setError( string( textBuilder.view() ) );
                return false;
            }
        }
        const bool bRemoved = _document.removeRow( _listEntry[static_cast<size_t>( entry )]._element );
        rebuild();
        return bRemoved;
    }

    bool AbilityCatalogEditModel::validateWithRuntimeLoader( string_view assetPath ) const
    {
        // 클래스 이름 · 참조 · 칸의 판정은 로더의 것이고 편집기가 따로 적지 않는다.
        AbilityCatalog catalog;
        return catalog.loadFromDetachedText( _document.getText(), assetPath );
    }
} // namespace sw::editor
