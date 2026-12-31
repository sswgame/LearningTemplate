#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Ability/Model/AbilityCatalogEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        using AbilityNameFunction = string ( * )();

        /** @brief 종류마다 이름 칸의 속성 이름입니다(그 원소를 읽는 칸 구조체의 멤버). 원소 이름은 열거자 옆 글이다(`AbilityEntryType`). */
        constexpr auto kArrAbilityNameAttribute = EnumArray<AbilityEntryType, AbilityNameFunction>::makeKeyed( {
            {      AbilityEntryType::Effect, &XMLFields::getMemberAttributeName<&AbilityEffectParams::_id>},
            {     AbilityEntryType::Ability,       &XMLFields::getMemberAttributeName<&AbilityParams::_id>},
            {  AbilityEntryType::AbilitySet,     &XMLFields::getMemberAttributeName<&AbilityIDParams::_id>},
            {AbilityEntryType::Presentation,   &XMLFields::getMemberAttributeName<&AbilityCueParams::_tag>},
        } );
    } // namespace

    AbilityCatalogEditModel::Reference::Reference()
        : _attribute{}
        , _label{}
        , _targetID{}
        , _from{ constant::InvalidIndex::kInt32 }
        , _element{ constant::InvalidIndex::kInt32 }
        , _target{}
        , _targetType{ AbilityEntryType::Effect }
        , _bRequired{ SW_FALSE }
        , _bInherited{ SW_FALSE }
    {
    }

    AbilityCatalogEditModel::AbilityCatalogEditModel( CommandStack& stack, DataInheritanceSource* pInheritanceSource )
        : _session{ stack, pInheritanceSource }
        , _listEntry{}
        , _listReference{}
        , _listIssue{}
        , _arrMapEntryByID{}
    {
        // Ctrl+Z · History 창 · 단추 어느 입구로 되돌려도 항목 표가 원문을 따라간다
        _session.editDocument().setUndoAppliedDelegate( SW_DELEGATE_METHOD( Delegate<void()>, &AbilityCatalogEditModel::rebuild, this ) );
    }

    bool AbilityCatalogEditModel::isDocumentPath( string_view assetPath )
    {
        // 문서가 스스로 밝히는 형식(루트 원소)으로 가른다. 팩 선언으로 가르면 일부러 깨 둔 테스트 카탈로그가 게임 데이터로 검사 · 쿠킹된다.
        string      text;
        XMLDocument document;
        return XMLDocument::isDocumentPath( assetPath ) && AssetIO::readTextAsset( AssetID( assetPath ), text ) && document.parse( text, assetPath ) &&
               document.getRoot( AbilityCatalog::kXMLRootName ).isValid();
    }

    bool AbilityCatalogEditModel::load( string_view text )
    {
        _session.open( string( AbilityCatalog::kAssetType._name ), string( text ) );
        rebuild();
        return getDocument().isParsed();
    }

    ReadResult AbilityCatalogEditModel::loadDocument( string_view path )
    {
        const ReadResult result = _session.loadDocument( path );
        if ( result == ReadResult::Invalid )
        {
            _session.setStatus( SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogReadFailed", TextArgumentList().addText( "path", path ) ) );
            return result;
        }
        // 세션은 종류를 경로로 가린다(팩 선언). 이 모델의 종류는 정해져 있어 그것으로 적는다 — 팩이 선언하지 않은 사본도 같은 종류다.
        _session.setTypeLabel( AbilityCatalog::kAssetType._name );
        // 잘 짜이지 않은 글도 열린 문서다 — 원문 오류를 보이고 저장은 세션이 막는다.
        const CatalogDocument& document = getDocument();
        _session.setStatus( document.isParsed() ? SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogOpened", TextArgumentList().addText( "path", path ) )
                                                : SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogNotWellFormed", TextArgumentList().addText( "path", path ).addText( "reason", document.getError() ) ) );
        rebuild();
        return result;
    }

    const utf8* AbilityCatalogEditModel::getElementName( AbilityEntryType type )
    {
        return type == AbilityEntryType::Count ? "" : EnumNameCache::getEnumText( type );
    }

    string AbilityCatalogEditModel::getCostAttributeName()
    {
        return XMLFields::getFieldAttributeName( &AbilityParams::_cost );
    }

    string AbilityCatalogEditModel::getCooldownAttributeName()
    {
        return XMLFields::getFieldAttributeName( &AbilityParams::_cooldown );
    }

    void AbilityCatalogEditModel::rebuild()
    {
        _listEntry.clear();
        _listReference.clear();
        _listIssue.clear();
        for ( unordered_map<string, int32>& mapEntry : _arrMapEntryByID )
        {
            mapEntry.clear();
        }
        if ( getDocument().isParsed() == false )
            return;
        collectEntries();
        collectReferences();
        collectIssues();
    }

    void AbilityCatalogEditModel::collectEntries()
    {
        const CatalogXMLText& parsed = getDocument().getParsed();
        for ( const int32 element : parsed.getRowIndices() )
        {
            const CatalogXMLElement& row = parsed.getElement( element );
            for ( const AbilityEntryType type : EnumRange<AbilityEntryType>{} )
            {
                if ( row._name != getElementName( type ) )
                    continue;
                const string* pName = row.findAttributeValue( kArrAbilityNameAttribute[type]() );
                _listEntry.push_back( Entry{ pName != nullptr ? *pName : string{}, element, type } );
                // 겹친 id 는 처음 것이 남는다(`collectIssues` 가 둘째부터 알린다)
                _arrMapEntryByID[type].try_emplace( _listEntry.back()._id, static_cast<int32>( _listEntry.size() ) - 1 );
            }
        }
    }

    bool AbilityCatalogEditModel::tryGetValue( int32 element, string_view attribute, string& outValue, bool& outbInherited ) const
    {
        const string* pOwn = getDocument().findCellValue( element, attribute );
        outbInherited      = false;
        if ( pOwn != nullptr )
        {
            outValue = *pOwn;
            return true;
        }
        const utf8* pInherited = getDocument().findInheritedValue( element, attribute );
        if ( pInherited == nullptr )
            return false;
        outValue      = pInherited;
        outbInherited = true;
        return true;
    }

    void AbilityCatalogEditModel::addReference( int32 from, int32 element, string_view attribute, string_view label, AbilityEntryType targetType, bool bRequired )
    {
        string value;
        bool   bInherited = false;
        // 빈 값(`cost=""`)은 "없음" 을 적은 것이다 — 부모의 값을 지운다. 참조가 아니다.
        if ( tryGetValue( element, attribute, value, bInherited ) == false || value.empty() )
            return;
        Reference reference;
        reference._attribute  = string( attribute );
        reference._label      = string( label );
        reference._targetID   = value;
        reference._from       = from;
        reference._element    = element;
        reference._target     = findEntry( targetType, value );
        reference._targetType = targetType;
        reference._bRequired  = bRequired ? SW_TRUE : SW_FALSE;
        reference._bInherited = bInherited ? SW_TRUE : SW_FALSE;
        _listReference.push_back( reference );
    }

    void AbilityCatalogEditModel::addCueReference( int32 from, int32 element, bool bRequired )
    {
        const size_t countBefore = _listReference.size();
        addReference( from, element, XMLFields::getFieldAttributeName( &AbilityTagParams::_tag ), "cue", AbilityEntryType::Presentation, bRequired );
        if ( _listReference.size() == countBefore )
            return; // 빈 태그
        Reference&            cue    = _listReference.back();
        const optional<TagID> cueTag = TagRegistry::find( cue._targetID );
        if ( cueTag.has_value() == false )
            return;
        for ( TagID tag = *cueTag; tag.isValid() && cue._target.has_value() == false; tag = TagRegistry::getParent( tag ) )
        {
            cue._target = findEntry( AbilityEntryType::Presentation, tag.getString() );
        }
    }

    void AbilityCatalogEditModel::collectReferences()
    {
        const CatalogXMLText& parsed = getDocument().getParsed();
        for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            const Entry&             entry = _listEntry[static_cast<size_t>( entryIndex )];
            const CatalogXMLElement& row   = parsed.getElement( entry._element );
            // `_base` 는 같은 종류의 부모 항목이다(항목 상속).
            if ( row.findAttributeValue( AssetXMLFormat::kBaseAttribute ) != nullptr )
                addReference( entryIndex, entry._element, AssetXMLFormat::kBaseAttribute, "base", entry._type, true );
            if ( entry._type == AbilityEntryType::Ability )
            {
                const string costName     = getCostAttributeName();
                const string cooldownName = getCooldownAttributeName();
                addReference( entryIndex, entry._element, costName, costName, AbilityEntryType::Effect, true );
                addReference( entryIndex, entry._element, cooldownName, cooldownName, AbilityEntryType::Effect, true );
            }
            for ( const int32 child : row._listChild )
            {
                const CatalogXMLElement& childElement = parsed.getElement( child );
                if ( entry._type == AbilityEntryType::AbilitySet && childElement._name == "Ability" )
                {
                    addReference( entryIndex, child, XMLFields::getFieldAttributeName( &AbilitySetAbilityEntry::_abilityID ), "set ability", AbilityEntryType::Ability, true );
                }
                else if ( entry._type == AbilityEntryType::AbilitySet && childElement._name == "Effect" )
                {
                    addReference( entryIndex, child, XMLFields::getFieldAttributeName( &AbilitySetEffectEntry::_effectID ), "set effect", AbilityEntryType::Effect, true );
                }
                else if ( entry._type == AbilityEntryType::Ability && childElement._name == "Param" )
                {
                    // 클래스가 이름으로 읽는 값이다 — 이펙트 id 와 같을 때만 연결로 둔다(문제로 세지 않는다).
                    const string        textName = XMLFields::getFieldAttributeName( &AbilityParamEntryParams::_text );
                    const string* const pText    = childElement.findAttributeValue( textName );
                    const string* const pName    = childElement.findAttributeValue( XMLFields::getFieldAttributeName( &AbilityParamEntryParams::_name ) );
                    if ( pText != nullptr && findEntry( AbilityEntryType::Effect, *pText ).has_value() )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "param %#", pName != nullptr ? *pName : string{} );
                        addReference( entryIndex, child, textName, textBuilder.toString(), AbilityEntryType::Effect, false );
                    }
                }
                else if ( entry._type == AbilityEntryType::Effect && childElement._name == "Cue" )
                {
                    addCueReference( entryIndex, child, false );
                }
                else if ( entry._type == AbilityEntryType::Presentation && childElement._name == "Item" )
                {
                    const string* const pType = childElement.findAttributeValue( XMLFields::getFieldAttributeName( &AbilityCueItemParams::_type ) );
                    if ( pType != nullptr && StringUtil::equals( *pType, AbilityCueItemEntry::kLinkedCueName, TextCase::IgnoreCase ) )
                        addCueReference( entryIndex, child, true );
                }
            }
        }
    }

    void AbilityCatalogEditModel::collectIssues()
    {
        for ( const Reference& reference : _listReference )
        {
            if ( reference._bRequired == SW_FALSE || reference._target.has_value() )
                continue;
            // 원소 · 칸 이름(type · label)은 데이터 철자라 번역하지 않는다.
            const Entry& from = _listEntry[static_cast<size_t>( reference._from )];
            _listIssue.push_back( Issue{ SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogMissingTarget", TextArgumentList().addText( "type", getElementName( from._type ) ).addText( "id", from._id ).addText( "label", reference._label ).addText( "target", reference._targetID ).addText( "targetType", getElementName( reference._targetType ) ) ),
                                         reference._from } );
        }
        // 같은 종류의 id 가 둘이면 뒤의 것이 앞의 것을 덮는다 — 실수로 보이게 둘째부터 알린다.
        for ( int32 entryIndex = 0; entryIndex < static_cast<int32>( _listEntry.size() ); ++entryIndex )
        {
            const Entry& entry = _listEntry[static_cast<size_t>( entryIndex )];
            if ( entry._id.empty() )
            {
                const string nameAttribute = kArrAbilityNameAttribute[entry._type]();
                _listIssue.push_back( Issue{ SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogEntryHasNoName", TextArgumentList().addText( "type", getElementName( entry._type ) ).addText( "attribute", nameAttribute ) ), entryIndex } );
                continue;
            }
            if ( findEntry( entry._type, entry._id ) != entryIndex )
                _listIssue.push_back( Issue{ SW_LOCKEYFORMAT( "EdPlugin", "AbilityCatalogEntryListedTwice", TextArgumentList().addText( "type", getElementName( entry._type ) ).addText( "id", entry._id ) ), entryIndex } );
        }
        for ( const Issue& issue : _listIssue )
        {
            _listEntry[static_cast<size_t>( issue._entry )]._bHasIssue = true;
        }
    }

    optional<int32> AbilityCatalogEditModel::findEntry( AbilityEntryType type, string_view id ) const
    {
        const auto itFound = ContainerUtil::find( _arrMapEntryByID[type], id );
        if ( itFound == _arrMapEntryByID[type].end() )
            return nullopt;
        return itFound->second;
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

    void AbilityCatalogEditModel::collectIDs( AbilityEntryType type, vector<string>& outListID ) const
    {
        outListID.clear();
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._type == type && entry._id.empty() == false )
                outListID.push_back( entry._id );
        }
    }

    bool AbilityCatalogEditModel::setReference( int32 reference, string_view targetID )
    {
        if ( VectorUtil::isValidIndex( _listReference, reference ) == false )
            return false;
        const Reference& target = _listReference[static_cast<size_t>( reference )];
        if ( string_view( target._targetID ) == targetID )
            return false;
        const bool bSet = _session.editDocument().setCell( target._element, target._attribute, targetID );
        rebuild();
        return bSet;
    }

    bool AbilityCatalogEditModel::setAbilityEffectSlot( int32 entry, string_view attribute, string_view effectID )
    {
        const bool bAbility    = VectorUtil::isValidIndex( _listEntry, entry ) && _listEntry[static_cast<size_t>( entry )]._type == AbilityEntryType::Ability;
        const bool bEffectSlot = attribute == getCostAttributeName() || attribute == getCooldownAttributeName();
        if ( bAbility == false || bEffectSlot == false )
            return false;
        const bool bSet = _session.editDocument().setCell( _listEntry[static_cast<size_t>( entry )]._element, attribute, effectID );
        rebuild();
        return bSet;
    }

    bool AbilityCatalogEditModel::addSetMember( int32 entry, AbilityEntryType memberType, string_view id )
    {
        const bool bSet         = VectorUtil::isValidIndex( _listEntry, entry ) && _listEntry[static_cast<size_t>( entry )]._type == AbilityEntryType::AbilitySet;
        const bool bMember      = memberType == AbilityEntryType::Ability || memberType == AbilityEntryType::Effect;
        const bool bValidMember = bSet && bMember && id.empty() == false;
        if ( bValidMember == false )
            return false;
        const bool   bAbility = memberType == AbilityEntryType::Ability;
        const string idName   = bAbility ? XMLFields::getFieldAttributeName( &AbilitySetAbilityEntry::_abilityID ) : XMLFields::getFieldAttributeName( &AbilitySetEffectEntry::_effectID );
        const bool   bAdded   = _session.editDocument().addChild( _listEntry[static_cast<size_t>( entry )]._element, bAbility ? "Ability" : "Effect",
                                                                  {
                                                                      CatalogXMLNewAttribute{ idName, string( id ) }
        } );
        rebuild();
        return bAdded;
    }

    expected<int32> AbilityCatalogEditModel::addEntry( AbilityEntryType type )
    {
        if ( type == AbilityEntryType::Count || _session.editDocument().addRow( getElementName( type ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the catalog document did not take a new row" } );
        rebuild();
        // 새 행은 그 종류 표의 끝이다.
        for ( int32 entryIndex = static_cast<int32>( _listEntry.size() ) - 1; entryIndex >= 0; --entryIndex )
        {
            if ( _listEntry[static_cast<size_t>( entryIndex )]._type == type )
                return entryIndex;
        }
        return unexpected( Error{ Error::Type::NotFound, "the new row is not in the rebuilt entry list" } );
    }

    optional<int32> AbilityCatalogEditModel::duplicateEntry( int32 entry )
    {
        if ( VectorUtil::isValidIndex( _listEntry, entry ) == false )
            return nullopt;
        const Entry source = _listEntry[static_cast<size_t>( entry )];
        if ( _session.editDocument().duplicateRow( source._element ) == false )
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
        if ( VectorUtil::isValidIndex( _listEntry, entry ) == false )
            return false;
        for ( const Reference& reference : _listReference )
        {
            if ( reference._target == entry && reference._bRequired == SW_TRUE )
            {
                const Entry&                             user = _listEntry[static_cast<size_t>( reference._from )];
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "'%#' is used by %# '%#' (%#) - change that first", _listEntry[static_cast<size_t>( entry )]._id, getElementName( user._type ), user._id,
                                          reference._label );
                _session.editDocument().setError( textBuilder.toString() );
                return false;
            }
        }
        const bool bRemoved = _session.editDocument().removeRow( _listEntry[static_cast<size_t>( entry )]._element );
        rebuild();
        return bRemoved;
    }

    void AbilityCatalogEditModel::validateSavedFile( string_view assetPath )
    {
        // 클래스 이름 · 참조 · 칸의 판정은 로더의 것이고 편집기가 따로 적지 않는다.
        AbilityCatalog catalog;
        const bool     bLoaded = catalog.loadFromDetachedText( getDocument().getText(), assetPath );
        vector<string> listWarning;
        if ( bLoaded == false )
            listWarning.push_back( SW_LOCKEY( "EdAbilityCatalog", "ValidationFailed" ) );
        _session.onValidated( bLoaded, std::move( listWarning ) );
    }
} // namespace sw::editor
