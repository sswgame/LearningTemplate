/**
 * @file AbilityDebugSections.cpp
 * @brief 런타임 Ability 디버거(HUD 섹션 `ability`)입니다 — 게임 창에서 에디터 Ability Debugger 와 같은 것을 읽는다.
 * @details 걸린 이펙트마다 남은 시간 · 스택 · 건 길(영역 · 상호작용 · 장치 — `AbilityEffectContext::_sourceName`), 멈춤(걸린 동안의 태그 조건) 표시,
 *          소유 태그, 그리고 최근 적용 · 거부(까닭) · 제거(원인) 기록. 읽기만 하고 꺼져 있으면 불리지 않는다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/Console/GameplayDebugTarget.h"

#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AbilityDebugSectionsInternal
        {
            static string formatSource( const hashed_string& sourceName ) { return sourceName.size() > 0 ? string( sourceName.c_str() ) : string( "ability/code" ); }

            static void writeAbility( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const      pManager = engine::findActiveObjectManager();
                const AbilitySystemComponent* const pAbility = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<AbilitySystemComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                if ( pAbility == nullptr )
                {
                    writer.addLine( "target", "none (no ability component in the active scene)" );
                    return;
                }
                writer.addLine( "target", pAbility->getOwner() != nullptr ? string( pAbility->getOwner()->getName().c_str() ) : string( "?" ) );
                uint32 lineCount = 1;
                for ( const unique_ptr<ActiveGameplayEffect>& pEffect : pAbility->getActiveEffects() )
                {
                    const bool bLiveEffect = pEffect != nullptr && pEffect->_bPendingRemove != SW_TRUE && pEffect->_spec._pDef != nullptr;
                    if ( bLiveEffect == false )
                        continue;
                    if ( ++lineCount > GameplayDebugTarget::kMaxLines / 2 )
                        break;
                    StringBuilder<constant::buffer::kMax256> value;
                    if ( pEffect->_duration > Duration::zero() )
                        value.appendFormat( "%#s", pEffect->_remaining.getRemaining() );
                    else
                        value.append( "infinite" );
                    value.appendFormat( " x%# from %#", pEffect->_stackCount, formatSource( pEffect->_spec._context._sourceName ) );
                    if ( pEffect->_bInhibited == SW_TRUE )
                        value.append( " (inhibited)" );
                    fixed_string<constant::buffer::kMax128> label;
                    label.assignFormatTruncated( "effect %#", pEffect->_spec._pDef->_id.c_str() );
                    writer.addLine( label.view(), value.view() );
                }
                StringBuilder<constant::buffer::kMax512> tags;
                for ( const TagID& tag : pAbility->getOwnedTagCounts().getTags().getTags() )
                {
                    const utf8* pName = tag.getString();
                    if ( tags.size() > 0 )
                        tags.append( ", " );
                    tags.append( pName != nullptr ? pName : "?" );
                }
                writer.addLine( "tags", tags.size() == 0 ? string_view( "-" ) : tags.view() );
                vector<AbilityEffectLogEntry> listLog;
                pAbility->collectEffectLog( listLog );
                for ( auto it = listLog.rbegin(); it != listLog.rend() && ++lineCount <= GameplayDebugTarget::kMaxLines; ++it )
                {
                    fixed_string<constant::buffer::kMax32> label;
                    label.assignFormat( "t %#", it->_time );
                    fixed_string<constant::buffer::kMax256> value;
                    value.assignFormatTruncated( "%# %# from %#", getEnumName( it->_kind ), it->_effectID.c_str(), formatSource( it->_sourceName ) );
                    writer.addLine( label.view(), value.view() );
                }
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( ability, "ability", "Ability (effects, tags, log)", 270, DebugHUDSectionFlag::kNone, &AbilityDebugSectionsInternal::writeAbility );
} // namespace sw
