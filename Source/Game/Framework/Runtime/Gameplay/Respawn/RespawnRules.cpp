#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnRules.h"

#include "Core/Base/Constants.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct RespawnRulesInternal
        {
            /** @brief `<Respawn>` 이 받는 자식 원소입니다 — 틀린 이름(`<Polcy>`)이 말없이 빠져 정책 하나가 사라지지 않게 한다. */
            static constexpr const utf8* kArrChildName[] = { "Policy" };

            static void appendError( string& inoutText, string_view error )
            {
                if ( inoutText.empty() == false )
                    inoutText += "; ";
                inoutText += error;
            }
        };
    } // namespace

    optional<int32> RespawnRules::findPolicyIndex( RespawnPolicyKind kind ) const
    {
        for ( size_t index = 0; index < _listPolicy.size(); ++index )
        {
            if ( _listPolicy[index]._kind == kind )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    string RespawnRules::describeErrors() const
    {
        string errors = ConfigRangeUtil::describeRangeErrors( *this );
        if ( _listPolicy.empty() )
            RespawnRulesInternal::appendError( errors, "no <Policy> - a death would never end" );
        bool bAnyAutomatic = false;
        for ( size_t index = 0; index < _listPolicy.size(); ++index )
        {
            const RespawnPolicyEntry& entry = _listPolicy[index];
            const string              range = ConfigRangeUtil::describeRangeErrors( entry );
            if ( range.empty() == false )
                RespawnRulesInternal::appendError( errors, range );
            if ( entry._kind >= RespawnPolicyKind::Count )
                RespawnRulesInternal::appendError( errors, "unknown policy kind" );
            // 요청은 정책 종류로 항목을 찾는다 — 같은 종류가 둘이면 뒤의 것의 횟수 · 비용에 영영 닿지 않는다.
            if ( findPolicyIndex( entry._kind ) != static_cast<int32>( index ) )
                RespawnRulesInternal::appendError( errors, "a policy kind is listed twice" );
            if ( entry._costAmount > 0 && entry._costCurrency.empty() )
                RespawnRulesInternal::appendError( errors, "a policy has costAmount without costCurrency" );
            if ( entry._bRequestOnly && entry._kind == RespawnPolicyKind::PlayerChoice )
                RespawnRulesInternal::appendError( errors, "PlayerChoice cannot be requestOnly (it is the step that takes requests)" );
            bAnyAutomatic = bAnyAutomatic || entry._bRequestOnly == false;
        }
        if ( _listPolicy.empty() == false && bAnyAutomatic == false )
            RespawnRulesInternal::appendError( errors, "every policy is requestOnly - nothing would ever be tried" );
        const bool bCurrencyPenalty = _penaltyCurrencyRatio > 0.0f || _penaltyCurrencyAmount > 0;
        if ( bCurrencyPenalty && _penaltyCurrency.empty() )
            RespawnRulesInternal::appendError( errors, "a currency penalty without penaltyCurrency" );
        return errors;
    }

    PropertyReadResult<RespawnRules> RespawnRules::readXML( const XMLNode& node, ValidationContext& context )
    {
        // 모양 판정은 문맥에 적는다.
        PropertyReadResult<RespawnRules> read = XMLFields::readProperties<RespawnRules>( node, context );
        read._bValid                          = node.reportUnknownChildren( RespawnRulesInternal::kArrChildName, context ) && read._bValid;
        read._bValid                          = GameDataXML::readChildrenInto( node, "Policy", context, read._value._listPolicy ) && read._bValid;
        if ( read._bValid == false )
            return read;
        const string errors = read._value.describeErrors();
        if ( errors.empty() == false )
        {
            context.addError( "RespawnRules.Invalid", "<Respawn> is invalid - %#", errors.c_str() );
            read._bValid = false;
        }
        return read;
    }
} // namespace sw
