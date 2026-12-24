#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct RunAccountProgressInternal
        {
            /** @brief 수 한 칸의 키와 자리입니다. */
            struct CountField
            {
                const utf8* _pKey;
                int32 RunAccountProgress::* _pMember;
            };
            /** @brief 랭크 목록 한 칸의 키 · 자리 · 담을 종류입니다. */
            struct RankField
            {
                const utf8* _pKey;
                RunBuild RunAccountProgress::* _pMember;
                RunUpgradeKind                 _kind;
            };

            static constexpr const utf8* kKeepsakeKey = "keepsake";
            static constexpr CountField  kArrCount[]  = {
                {  "gold",        &RunAccountProgress::_gold},
                {  "runs",    &RunAccountProgress::_runCount},
                {"deaths",  &RunAccountProgress::_deathCount},
                {  "heat", &RunAccountProgress::_heatCleared},
            };
            static constexpr RankField kArrRank[] = {
                {"permanent",  &RunAccountProgress::_permanent, RunUpgradeKind::Permanent},
                {"condition", &RunAccountProgress::_conditions, RunUpgradeKind::Condition},
                {     "bond",  &RunAccountProgress::_bondBuild,  RunUpgradeKind::Keepsake},
            };

            static void appendLine( string& outText, const utf8* pKey )
            {
                outText += pKey;
                outText += "=";
            }

            /** @brief 줄 하나를 @p progress 에 담습니다. */
            static bool readLine( const RunUpgradeCatalog& catalog, string_view key, string_view value, RunAccountProgress& progress )
            {
                for ( const CountField& field : kArrCount )
                {
                    if ( key != field._pKey )
                        continue;
                    int32& target = progress.*field._pMember;
                    return StringUtil::parseInt( value, target ) && target >= 0;
                }
                if ( key == kKeepsakeKey )
                {
                    progress._keepsakeID = hashed_string( string( value ) );
                    return true;
                }
                for ( const RankField& field : kArrRank )
                {
                    if ( key != field._pKey )
                        continue;
                    string_view id;
                    string_view rankText;
                    if ( StringUtil::trySplitOnce( value, ':', id, rankText ) == false )
                        return false;
                    SkillRank rank;
                    rank._id                          = hashed_string( string( id ) );
                    const RunUpgradeDef* const pDef   = catalog.find( rank._id );
                    RunBuild&                  build  = progress.*field._pMember;
                    const bool                 bKnown = pDef != nullptr && pDef->_kind == field._kind && build.getRank( rank._id ) == 0;
                    if ( bKnown == false || StringUtil::parseInt( rankText, rank._rank ) == false )
                        return false;
                    const bool bInRange = 1 <= rank._rank && rank._rank <= pDef->_maxRank;
                    if ( bInRange == false )
                        return false;
                    build._listRank.push_back( rank );
                    return true;
                }
                return false;
            }
        };
    } // namespace

    string RunAccountProgress::toText() const
    {
        using Internal = RunAccountProgressInternal;

        string text;
        for ( const Internal::CountField& field : Internal::kArrCount )
        {
            Internal::appendLine( text, field._pKey );
            StringUtil::appendNumber( text, this->*field._pMember );
            text += "\n";
        }
        if ( _keepsakeID.empty() == false )
        {
            Internal::appendLine( text, Internal::kKeepsakeKey );
            text += _keepsakeID.c_str();
            text += "\n";
        }
        for ( const Internal::RankField& field : Internal::kArrRank )
        {
            for ( const SkillRank& rank : ( this->*field._pMember )._listRank )
            {
                Internal::appendLine( text, field._pKey );
                text += rank._id.c_str();
                text += ":";
                StringUtil::appendNumber( text, rank._rank );
                text += "\n";
            }
        }
        return text;
    }

    bool RunAccountProgress::fromText( const RunUpgradeCatalog& catalog, string_view text )
    {
        RunAccountProgress read;
        for ( const string_view line : StringUtil::split( text, "\n" ) )
        {
            if ( line.empty() )
                continue;
            string_view key;
            string_view value;
            if ( StringUtil::trySplitOnce( line, '=', key, value ) == false || RunAccountProgressInternal::readLine( catalog, key, value, read ) == false )
                return false;
        }
        if ( read._keepsakeID.empty() == false && read._bondBuild.getRank( read._keepsakeID ) == 0 )
            return false;
        *this = std::move( read );
        return true;
    }

    bool RunAccountProgress::load( const RunUpgradeCatalog& catalog, string_view fileName )
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        vector<uint8>               bytes;
        if ( pStats == nullptr || pStats->readProgressFile( fileName, bytes ) == false )
            return true;
        if ( fromText( catalog, string_view( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() ) ) )
            return true;
        SW_LOG_ERROR_ID( "RunAccountProgress.Refused", "Run progress '%#' does not fit the upgrade catalog - this run starts empty and the file is left as it is", string( fileName ).c_str() );
        return false;
    }

    void RunAccountProgress::save( string_view fileName ) const
    {
        const string                text   = toText();
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->writeProgressFile( fileName, vector<uint8>( text.begin(), text.end() ) ) == false )
            SW_LOG_WARNING_ID( "RunAccountProgress.NotSaved", "Run progress '%#' could not be saved - it is lost when this game ends", string( fileName ).c_str() );
    }
} // namespace sw
