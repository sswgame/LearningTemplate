/**
 * @file SkillTreeStateDebugLines.cpp
 * @brief `SkillTreeState::writeDebugLines`(스킬 디버거 줄)입니다. 개발 도구 · 테스트만 불러 `Dev/` 에 두고 배포 구성은 짓지 않는다.
 * @details 줄을 받는 글쓴이(`DebugHUDSectionWriter`)가 개발 전용이다. 멤버라 GameFrameworkDev 로 옮기지 못한다(`AIDirectorDebug.cpp` 와 같다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DebugHUDSectionFormat.h"

#include "Game/Framework/Runtime/Gameplay/Progression/SkillTreeCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void SkillTreeState::writeDebugLines( DebugHUDSectionWriter& writer, int32 characterLevel, uint32 maxLines ) const
    {
        if ( _pTree == nullptr )
        {
            writer.addLine( "skills", "no tree" );
            return;
        }
        fixed_string<constant::buffer::kMax128> treeLabel;
        treeLabel.assignFormatTruncated( "tree %#", _pTree->_id.c_str() );
        writer.addLineFormat( treeLabel.view(), "points %#, spent %#, level %#", _points, getSpentPoints(), characterLevel );
        uint32 written = 1;
        for ( size_t index = 0; index < _pTree->_listSkill.size(); ++index )
        {
            if ( written >= maxLines )
            {
                writer.addLineFormat( "...", "%# more", static_cast<uint64>( _pTree->_listSkill.size() - index ) );
                return;
            }
            const SkillDef&                          skill  = _pTree->_listSkill[index];
            const SkillResult                        result = evaluateRankUp( skill._id, characterLevel );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%#/%# next: %#", _listRank[index], skill._maxRank, getEnumName( result ) );
            switch ( result )
            {
                case SkillResult::LevelTooLow:
                    value.appendFormat( " (needs level %#)", skill._requiredLevel );
                    break;
                case SkillResult::TierLocked:
                    value.appendFormat( " (spent %#/%#)", getSpentPoints(), skill._requiredSpent );
                    break;
                case SkillResult::RequirementMissing:
                    for ( const SkillRequirement& requirement : skill._listRequirement )
                    {
                        if ( getRank( requirement._skillID ) < requirement._rank )
                            value.appendFormat( " (needs %#:%#)", requirement._skillID.c_str(), requirement._rank );
                    }
                    break;
                case SkillResult::GroupTaken:
                    value.appendFormat( " (group %#)", skill._group.c_str() );
                    break;
                case SkillResult::NotEnoughPoints:
                    value.appendFormat( " (points %#/%#)", _points, skill._cost );
                    break;
                case SkillResult::Ok:
                case SkillResult::UnknownSkill:
                case SkillResult::MaxRank:
                case SkillResult::RequiredByOther:
                    break;
            }
            writer.addLine( skill._id.c_str(), value.view() );
            ++written;
        }
    }
} // namespace sw
