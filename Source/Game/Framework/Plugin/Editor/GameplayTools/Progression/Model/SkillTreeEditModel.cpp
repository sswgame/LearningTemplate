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
                return VectorUtil::findIndexIf<uint32>( tree._skills, [id]( const SkillRow& skill )
                { return string_view( skill._id ) == id; } );
            }
        };
    } // namespace

    optional<uint32> SkillRow::findRequirement( uint32 required ) const
    {
        return VectorUtil::findIndexBy<&SkillRequirementRow::_skill, uint32>( _requirements, required );
    }

    SkillTreeEditModel::SkillTreeEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<SkillTreeCatalog>{ stack, std::move( readInteraction ) }
        , _trees{}
    {
    }

    void SkillTreeEditModel::rebuildRows()
    {
        using Internal = SkillTreeEditModelInternal;
        _trees.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         treeElements;
        vector<int32>         skillElements;
        vector<int32>         requirementElements;
        collectChildren( parsed.getRootIndex(), Internal::kTreeElement, treeElements );
        const string treeIDName  = XMLFields::getFieldAttributeName( &SkillTreeHeaderParams::_id );
        const string skillIDName = XMLFields::getFieldAttributeName( &SkillDef::_id );
        const string nameName    = XMLFields::getFieldAttributeName( &SkillDef::_name );
        const string requireName = XMLFields::getFieldAttributeName( &SkillDef::_requirements );
        for ( const int32 treeElement : treeElements )
        {
            // 값은 런타임이 읽은 것이다(적지 않은 칸의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const string_view   treeID = parsed.getElement( treeElement ).getAttributeValue( treeIDName );
            const SkillTreeDef* pTree  = _runtime.find( hashed_string( treeID ) );
            if ( pTree == nullptr )
                continue;
            SkillTreeRow tree;
            tree._id      = string( treeID );
            tree._element = treeElement;
            collectChildren( treeElement, Internal::kSkillElement, skillElements );
            for ( const int32 skillElement : skillElements )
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
                tree._skills.push_back( std::move( row ) );
            }
            // 선행은 뒤에 적힌 스킬도 가리킨다 — 스킬을 다 모은 뒤 번호로 푼다
            for ( SkillRow& row : tree._skills )
            {
                const SkillDef* pSkill = pTree->findSkill( hashed_string( row._id ) );
                collectChildren( row._element, requireName, requirementElements );
                if ( matchRuntimeCount( requirementElements.size(), pSkill->_requirements.size() ) == false )
                {
                    _trees.clear();
                    return;
                }
                for ( size_t index = 0; index < requirementElements.size(); ++index )
                {
                    const SkillRequirement& requirement = pSkill->_requirements[index];
                    const optional<uint32>  required    = Internal::findSkillIndex( tree, requirement._skillID.c_str() );
                    if ( required.has_value() )
                        row._requirements.push_back( SkillRequirementRow{ *required, requirement._rank, requirementElements[index] } );
                }
            }
            _trees.push_back( std::move( tree ) );
        }
    }

    const SkillRow* SkillTreeEditModel::findSkill( uint32 tree, uint32 skill ) const
    {
        const bool bKnown = tree < _trees.size() && skill < _trees[tree]._skills.size();
        return bKnown ? &_trees[tree]._skills[skill] : nullptr;
    }

    optional<uint32> SkillTreeEditModel::addSkill( uint32 tree )
    {
        using Internal = SkillTreeEditModelInternal;
        if ( tree >= _trees.size() )
            return nullopt;
        const SkillTreeRow&                    row = _trees[tree];
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = row._skills.size() + 1;; ++number )
        {
            formatstring( id, "skill%#", number );
            if ( Internal::findSkillIndex( row, id.c_str() ).has_value() == false )
                break;
        }
        if ( addElement( row._element, Internal::kSkillElement, {
                                                                    CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &SkillDef::_id ), id.c_str() }
        } ) == false )
            return nullopt;
        return Internal::findSkillIndex( _trees[tree], id.c_str() );
    }

    bool SkillTreeEditModel::removeSkills( uint32 tree, const vector<uint32>& skills )
    {
        vector<int32> removedElements;
        for ( const uint32 skill : skills )
        {
            const SkillRow* pSkill = findSkill( tree, skill );
            if ( pSkill == nullptr )
                return false;
            removedElements.push_back( pSkill->_element );
        }
        if ( removedElements.empty() )
            return false;
        const vector<SkillRow>& rows = _trees[tree]._skills;
        for ( uint32 skill = 0; skill < static_cast<uint32>( rows.size() ); ++skill )
        {
            if ( VectorUtil::contains( skills, skill ) )
                continue; // 원소째 빠진다
            for ( const SkillRequirementRow& requirement : rows[skill]._requirements )
            {
                if ( VectorUtil::contains( skills, requirement._skill ) )
                    removedElements.push_back( requirement._element );
            }
        }
        return editElements( {}, std::move( removedElements ) );
    }

    bool SkillTreeEditModel::addRequirement( uint32 tree, uint32 skill, uint32 required )
    {
        const SkillRow* pSkill = findSkill( tree, skill );
        if ( pSkill == nullptr || findSkill( tree, required ) == nullptr )
            return false;
        if ( skill == required || pSkill->findRequirement( required ).has_value() )
            return false;
        return addElement( pSkill->_element, XMLFields::getFieldAttributeName( &SkillDef::_requirements ),
                           {
                               CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &SkillRequirement::_skillID ), _trees[tree]._skills[required]._id }
        } );
    }

    bool SkillTreeEditModel::removeRequirements( uint32 tree, const vector<SkillRequirementLink>& links )
    {
        vector<int32> removedElements;
        for ( const SkillRequirementLink& link : links )
        {
            const SkillRow*        pSkill = findSkill( tree, link._skill );
            const optional<uint32> index  = pSkill != nullptr ? pSkill->findRequirement( link._required ) : nullopt;
            if ( index.has_value() == false )
                return false;
            (void)VectorUtil::addUnique( removedElements, pSkill->_requirements[*index]._element ); // 같은 선행을 두 번 골랐어도 원소는 한 번 뺀다
        }
        return removedElements.empty() == false && editElements( {}, std::move( removedElements ) );
    }

    bool SkillTreeEditModel::setRequirementRank( uint32 tree, uint32 skill, uint32 required, int32 rank )
    {
        const SkillRow*        pSkill = findSkill( tree, skill );
        const optional<uint32> index  = pSkill != nullptr ? pSkill->findRequirement( required ) : nullopt;
        if ( index.has_value() == false || pSkill->_requirements[*index]._rank == rank )
            return false;
        return setAttributes( pSkill->_requirements[*index]._element, { makeInteger( XMLFields::getFieldAttributeName( &SkillRequirement::_rank ), rank ) } );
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
