#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Progression/Model/SkillTreeEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        struct SkillTreeEditModelInternal
        {
            // 원소 이름은 런타임 로더(`SkillTreeCatalog::loadRoot` · `loadTree`)가 읽는 철자다.
            static constexpr const utf8* kTreeElement  = "Tree";
            static constexpr const utf8* kSkillElement = "Skill";

            /** @brief 트리에서 id 가 @p id 인 스킬의 번호입니다. 없으면 비어 있습니다. */
            static optional<uint32> findSkillIndex( const SkillTreeRow& tree, string_view id )
            {
                return VectorUtil::findIndexIf<uint32>( tree._listSkill, [id]( const SkillRow& skill )
                { return string_view( skill._id ) == id; } );
            }
        };
    } // namespace

    optional<uint32> SkillRow::findRequirement( uint32 required ) const
    {
        return VectorUtil::findIndexBy<&SkillRequirementRow::_skill, uint32>( _listRequirement, required );
    }

    SkillTreeEditModel::SkillTreeEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<SkillTreeCatalog>{ stack, std::move( readInteraction ) }
        , _listTree{}
    {
    }

    void SkillTreeEditModel::rebuildRows()
    {
        using Internal = SkillTreeEditModelInternal;
        _listTree.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listTreeElement;
        vector<int32>         listSkillElement;
        collectChildren( parsed.getRootIndex(), Internal::kTreeElement, listTreeElement );
        const string treeIDName  = XMLFields::getFieldAttributeName( &SkillTreeHeaderParams::_id );
        const string skillIDName = XMLFields::getFieldAttributeName( &SkillDef::_id );
        const string nameName    = XMLFields::getFieldAttributeName( &SkillDef::_name );
        for ( const int32 treeElement : listTreeElement )
        {
            // 값은 런타임이 읽은 것이다(적지 않은 칸의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const string_view   treeID = parsed.getElement( treeElement ).getAttributeValue( treeIDName );
            const SkillTreeDef* pTree  = _runtime.find( hashed_string( treeID ) );
            if ( pTree == nullptr )
                continue;
            SkillTreeRow tree;
            tree._id      = string( treeID );
            tree._element = treeElement;
            collectChildren( treeElement, Internal::kSkillElement, listSkillElement );
            for ( const int32 skillElement : listSkillElement )
            {
                const CatalogXMLElement& element = parsed.getElement( skillElement );
                const string_view        skillID = element.getAttributeValue( skillIDName );
                const SkillDef*          pSkill  = pTree->findSkill( hashed_string( skillID ) );
                if ( pSkill == nullptr )
                    continue;
                SkillRow row;
                row._id            = string( skillID );
                row._name          = string( element.getAttributeValue( nameName ) );
                row._group         = pSkill->_group.c_str();
                row._ability       = pSkill->_ability.c_str();
                row._maxRank       = pSkill->_maxRank;
                row._cost          = pSkill->_cost;
                row._requiredLevel = pSkill->_requiredLevel;
                row._requiredSpent = pSkill->_requiredSpent;
                row._depth         = pTree->computeDepth( pSkill->_id );
                row._element       = skillElement;
                tree._listSkill.push_back( std::move( row ) );
            }
            // 선행은 뒤에 적힌 스킬도 가리킨다 — 스킬을 다 모은 뒤 번호로 푼다
            for ( SkillRow& row : tree._listSkill )
            {
                const SkillDef* pSkill = pTree->findSkill( hashed_string( row._id ) );
                for ( const SkillRequirement& requirement : pSkill->_listRequirement )
                {
                    const optional<uint32> required = Internal::findSkillIndex( tree, requirement._skillID.c_str() );
                    if ( required.has_value() )
                        row._listRequirement.push_back( SkillRequirementRow{ *required, requirement._rank } );
                }
            }
            _listTree.push_back( std::move( tree ) );
        }
    }

    const SkillRow* SkillTreeEditModel::findSkill( uint32 tree, uint32 skill ) const
    {
        const bool bKnown = tree < _listTree.size() && skill < _listTree[tree]._listSkill.size();
        return bKnown ? &_listTree[tree]._listSkill[skill] : nullptr;
    }

    string SkillTreeEditModel::makeRequirementText( const SkillTreeRow& tree, const vector<SkillRequirementRow>& listRequirement )
    {
        string text;
        for ( const SkillRequirementRow& requirement : listRequirement )
        {
            if ( text.empty() == false )
                text += ",";
            text += tree._listSkill[requirement._skill]._id;
            if ( requirement._rank == 1 )
                continue;
            fixed_string<constant::buffer::kMax32> rank;
            formatstring( rank, ":%#", requirement._rank );
            text += rank.c_str();
        }
        return text;
    }

    bool SkillTreeEditModel::setRequirements( uint32 tree, uint32 skill, const vector<SkillRequirementRow>& listRequirement )
    {
        const SkillTreeRow& row = _listTree[tree];
        return setText( row._listSkill[skill]._element, XMLFields::getFieldAttributeName( &SkillDef::_listRequirement ), makeRequirementText( row, listRequirement ) );
    }

    optional<uint32> SkillTreeEditModel::addSkill( uint32 tree )
    {
        using Internal = SkillTreeEditModelInternal;
        if ( tree >= _listTree.size() )
            return nullopt;
        const SkillTreeRow&                    row = _listTree[tree];
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = row._listSkill.size() + 1;; ++number )
        {
            formatstring( id, "skill%#", number );
            if ( Internal::findSkillIndex( row, id.c_str() ).has_value() == false )
                break;
        }
        if ( addElement( row._element, Internal::kSkillElement, {
                                                                    CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &SkillDef::_id ), id.c_str() }
        } ) == false )
            return nullopt;
        return Internal::findSkillIndex( _listTree[tree], id.c_str() );
    }

    bool SkillTreeEditModel::removeSkills( uint32 tree, const vector<uint32>& listSkill )
    {
        vector<int32> listRemovedElement;
        for ( const uint32 skill : listSkill )
        {
            const SkillRow* pSkill = findSkill( tree, skill );
            if ( pSkill == nullptr )
                return false;
            listRemovedElement.push_back( pSkill->_element );
        }
        if ( listRemovedElement.empty() )
            return false;
        vector<SkillRequirementLink> listLink;
        const vector<SkillRow>&      listRow = _listTree[tree]._listSkill;
        for ( uint32 skill = 0; skill < static_cast<uint32>( listRow.size() ); ++skill )
        {
            if ( VectorUtil::contains( listSkill, skill ) )
                continue; // 원소째 빠진다
            for ( const SkillRequirementRow& requirement : listRow[skill]._listRequirement )
            {
                if ( VectorUtil::contains( listSkill, requirement._skill ) )
                    listLink.push_back( SkillRequirementLink{ skill, requirement._skill } );
            }
        }
        return removeLinksAndElements( tree, listLink, std::move( listRemovedElement ) );
    }

    bool SkillTreeEditModel::removeLinksAndElements( uint32 tree, const vector<SkillRequirementLink>& listLink, vector<int32> listRemovedElement )
    {
        const SkillTreeRow&             row = _listTree[tree];
        vector<CatalogElementAttribute> listAttribute;
        for ( uint32 skill = 0; skill < static_cast<uint32>( row._listSkill.size() ); ++skill )
        {
            const SkillRow&             other = row._listSkill[skill];
            vector<SkillRequirementRow> listLeft;
            for ( const SkillRequirementRow& requirement : other._listRequirement )
            {
                const bool bRemoved = VectorUtil::findIndexIf( listLink, [skill, &requirement]( const SkillRequirementLink& link )
                { return link._skill == skill && link._required == requirement._skill; } )
                                          .has_value();
                if ( bRemoved == false )
                    listLeft.push_back( requirement );
            }
            if ( listLeft.size() == other._listRequirement.size() )
                continue;
            CatalogElementAttribute attribute;
            attribute._element = other._element;
            attribute._name    = XMLFields::getFieldAttributeName( &SkillDef::_listRequirement );
            if ( listLeft.empty() == false )
                attribute._value = makeRequirementText( row, listLeft );
            listAttribute.push_back( std::move( attribute ) );
        }
        return editElements( listAttribute, std::move( listRemovedElement ) );
    }

    bool SkillTreeEditModel::addRequirement( uint32 tree, uint32 skill, uint32 required )
    {
        const SkillRow* pSkill = findSkill( tree, skill );
        if ( pSkill == nullptr || findSkill( tree, required ) == nullptr )
            return false;
        if ( skill == required || pSkill->findRequirement( required ).has_value() )
            return false;
        vector<SkillRequirementRow> listRequirement = pSkill->_listRequirement;
        listRequirement.push_back( SkillRequirementRow{ required, 1 } );
        return setRequirements( tree, skill, listRequirement );
    }

    bool SkillTreeEditModel::removeRequirements( uint32 tree, const vector<SkillRequirementLink>& listLink )
    {
        for ( const SkillRequirementLink& link : listLink )
        {
            const SkillRow* pSkill = findSkill( tree, link._skill );
            if ( pSkill == nullptr || pSkill->findRequirement( link._required ).has_value() == false )
                return false;
        }
        return listLink.empty() == false && removeLinksAndElements( tree, listLink, {} );
    }

    bool SkillTreeEditModel::setRequirementRank( uint32 tree, uint32 skill, uint32 required, int32 rank )
    {
        const SkillRow*        pSkill = findSkill( tree, skill );
        const optional<uint32> index  = pSkill != nullptr ? pSkill->findRequirement( required ) : nullopt;
        if ( index.has_value() == false || pSkill->_listRequirement[*index]._rank == rank )
            return false;
        vector<SkillRequirementRow> listRequirement = pSkill->_listRequirement;
        listRequirement[*index]._rank               = rank;
        return setRequirements( tree, skill, listRequirement );
    }

    bool SkillTreeEditModel::setSkillText( uint32 tree, uint32 skill, string_view attribute, string_view value )
    {
        const SkillRow* pSkill = findSkill( tree, skill );
        return pSkill != nullptr && setText( pSkill->_element, attribute, value );
    }

    bool SkillTreeEditModel::setSkillInteger( uint32 tree, uint32 skill, string_view attribute, int32 value )
    {
        const SkillRow* pSkill = findSkill( tree, skill );
        return pSkill != nullptr && setText( pSkill->_element, attribute, makeInteger( attribute, value )._value );
    }
} // namespace sw::editor
