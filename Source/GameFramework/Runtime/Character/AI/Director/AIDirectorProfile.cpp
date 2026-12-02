#include "pch.h"

#include "GameFramework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StagedRead.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        struct AIDirectorProfileInternal
        {
            static constexpr const utf8* kArrRootAttribute[] = { "startPhase" };

            /** @brief 표에 없는 속성마다 오류를 남깁니다. @p bCondition 이면 일정 조건 속성도 받습니다. 모르는 것이 있으면 false 입니다. */
            template <size_t Count>
            static bool validateAttributes( const XMLNode& node, const utf8* const ( &arrKnown )[Count], bool bCondition, ValidationContext& context )
            {
                const bool bKnown = node.reportUnknownAttributes( arrKnown, context, bCondition ? &ScheduleCondition::isConditionAttribute : nullptr );
                return bKnown;
            }

            /** @brief @p node 의 자식 중 @p arrKnown 에 없는 원소마다 오류를 남깁니다. 모르는 것이 있으면 false 입니다. */
            template <size_t Count>
            static bool validateChildren( const XMLNode& node, const utf8* const ( &arrKnown )[Count], ValidationContext& context )
            {
                const bool bKnown = node.reportUnknownChildren( arrKnown, context );
                return bKnown;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AIDirectorProfile::AIDirectorProfile()
        : _intensity{}
        , _listPhase{}
        , _listPool{}
        , _startPhase{}
        , _startPhaseIndex{}
    {
    }

    bool AIDirectorProfile::loadFromAsset( const AssetID& assetID )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        // 새 프로필에 읽고 통과해야 옮긴다 — 진 다시 읽기가 돌던 프로필을 지우지 않는다.
        const bool bLoaded = XMLReadUtil::loadRootOrWarn( doc, assetID, "AIDirector", root, context ) && StagedRead::into( *this, [&]( AIDirectorProfile& staged )
        { return staged.loadRoot( XMLCatalogRoot{ root }, context ); } );
        (void)context.report();
        return bLoaded;
    }

    bool AIDirectorProfile::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        const bool        bLoaded = XMLReadUtil::parseRootOrWarn( doc, xmlText, context, "AIDirector", root ) && StagedRead::into( *this, [&]( AIDirectorProfile& staged )
               { return staged.loadRoot( XMLCatalogRoot{ root }, context ); } );
        (void)context.report();
        return bLoaded;
    }

    void AIDirectorProfile::clear()
    {
        _intensity = AIDirectorIntensityDef{};
        _listPhase.clear();
        _listPool.clear();
        _startPhase      = hashed_string{};
        _startPhaseIndex = nullopt;
    }

    optional<int32> AIDirectorProfile::findPhaseIndex( const hashed_string& phaseID ) const
    {
        return VectorUtil::findIndexBy<&AIDirectorPhaseDef::_id, int32>( _listPhase, phaseID );
    }

    optional<int32> AIDirectorProfile::findSignalIndex( const hashed_string& signalID ) const
    {
        return VectorUtil::findIndexBy<&AIDirectorSignalDef::_id, int32>( _intensity._listSignal, signalID );
    }

    void AIDirectorProfile::collectEncounterIDs( vector<hashed_string>& outListID ) const
    {
        for ( const AIDirectorPoolDef& pool : _listPool )
        {
            for ( const AIDirectorEncounterDef& encounter : pool._listEncounter )
            {
                VectorUtil::addUnique( outListID, encounter._id );
            }
        }
    }

    bool AIDirectorProfile::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Internal = AIDirectorProfileInternal;
        // 빈 프로필에 읽는다(`loadFromAsset` · `loadFromDetachedText` 가 새 값을 넘기고, 지면 버린다).
        bool bValid = Internal::validateAttributes( root.getRawNode(), Internal::kArrRootAttribute, false, context ); // 손 읽기: 루트 속성 이름만 본다
        _startPhase = hashed_string( root.getAttributeText( "startPhase" ) );

        /** 풀은 달력 이름를 받아야 해서 문맥을 든 읽는 쪽을 둔다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. */
        struct DirectorElementReader
        {
            AIDirectorProfile&      _profile;
            ScheduleConditionSchema _conditionSchema;

            bool loadCalendar( const XMLNode& node, ValidationContext& context )
            {
                auto [schema, bRead] = XMLFields::readProperties<ScheduleConditionSchema>( node, context );
                _conditionSchema     = std::move( schema );
                return bRead;
            }
            bool loadIntensity( const XMLNode& node, ValidationContext& context ) { return _profile.readIntensity( node, context ); }
            bool loadPhase( const XMLNode& node, ValidationContext& context ) { return _profile.readPhase( node, context ); }
            bool loadPool( const XMLNode& node, ValidationContext& context ) { return _profile.readPool( node, _conditionSchema, context ); }
        };
        // 조건 이름 표는 풀보다 먼저 읽는다(파일 안 순서와 상관없이).
        using Element                          = XMLCatalogElement<DirectorElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&DirectorElementReader::loadCalendar>( "Calendar" ).uncounted(),
            Element::of<&DirectorElementReader::loadIntensity>( "Intensity" ).uncounted(),
            Element::of<&DirectorElementReader::loadPhase>( "Phase" ).uncounted(),
            Element::of<&DirectorElementReader::loadPool>( "Pool" ).uncounted(),
        };
        DirectorElementReader reader{ *this, {} };
        bValid = XMLCatalogReadResult::readInTableOrder( reader, root, context, kArrElement ).isClean() && bValid;
        bValid = resolveReferences( context ) && bValid;
        return bValid;
    }

    bool AIDirectorProfile::readIntensity( const XMLNode& node, ValidationContext& context )
    {
        using Internal                                    = AIDirectorProfileInternal;
        static constexpr const utf8* kArrIntensityChild[] = { "Signal" };
        bool                         bValid               = Internal::validateChildren( node, kArrIntensityChild, context );
        auto [intensity, bIntensityRead]                  = XMLFields::readProperties<AIDirectorIntensityDef>( node, context );
        _intensity                                        = std::move( intensity );
        bValid                                            = bIntensityRead && bValid;
        const auto readSignal                             = [&]( const XMLNode& child, AIDirectorSignalDef& outSignal )
        {
            auto [signalDef, bSignalRead] = XMLFields::readProperties<AIDirectorSignalDef>( child, context );
            outSignal                     = std::move( signalDef );
            if ( bSignalRead == false ) // 종류는 ENUM() 이름(필수)
                return false;
            if ( findSignalIndex( outSignal._id ).has_value() )
            {
                context.addError( "AIDirectorProfile.SignalDeclaredTwice", "signal '%#' is declared twice", outSignal._id.c_str() );
                return false;
            }
            return true;
        };
        bValid = GameDataXML::readChildrenInto( node, "Signal", _intensity._listSignal, readSignal ) && bValid;
        return bValid;
    }

    bool AIDirectorProfile::readPhase( const XMLNode& node, ValidationContext& context )
    {
        using Internal                                = AIDirectorProfileInternal;
        static constexpr const utf8* kArrPhaseChild[] = { "Curve", "Exit" };
        bool                         bValid           = Internal::validateChildren( node, kArrPhaseChild, context );
        auto [phase, bPhaseRead]                      = XMLFields::readProperties<AIDirectorPhaseDef>( node, context );
        if ( bPhaseRead == false )
            return false;
        bValid = GameDataXML::readFloatCurve( node, "Curve", 0.0f, phase._spawnCurve, context ) && bValid; // 키가 없으면 곡선이 대체값을 쓴다
        bValid = GameDataXML::readChildrenInto( node, "Exit", context, phase._listExit ) && bValid;
        if ( findPhaseIndex( phase._id ).has_value() )
        {
            context.addError( "AIDirectorProfile.PhaseDeclaredTwice", "phase '%#' is declared twice", phase._id.c_str() );
            return false;
        }
        _listPhase.push_back( phase );
        return bValid;
    }

    bool AIDirectorProfile::readPool( const XMLNode& node, const ScheduleConditionSchema& conditionSchema, ValidationContext& context )
    {
        using Internal                               = AIDirectorProfileInternal;
        static constexpr const utf8* kArrPoolChild[] = { "Encounter" };
        bool                         bValid          = Internal::validateChildren( node, kArrPoolChild, context );
        // 종류는 적지 않으면 조우 풀이다(Def 초기값). 계기는 반드시 적는다 — 둘 다 ENUM() 이름이다.
        auto [pool, bPoolRead] = XMLFields::readProperties<AIDirectorPoolDef>( node, context );
        if ( bPoolRead == false )
            return false;
        if ( pool._trigger == AIDirectorPoolTrigger::PhaseEnter && pool._phase.empty() )
        {
            context.addError( "AIDirectorProfile.PoolTriggeredPhaseEnter", "pool '%#' is triggered on phase enter but names no phase", pool._id.c_str() );
            bValid = false;
        }

        for ( XMLNode child = node.findChild( "Encounter" ); child; child = child.findNextSibling( "Encounter" ) )
        {
            auto [encounter, bEncounterRead] = XMLFields::readProperties<AIDirectorEncounterDef>( child, context, {}, &ScheduleCondition::isConditionAttribute );
            if ( bEncounterRead == false )
            {
                bValid = false;
                continue;
            }
            bValid = encounter._condition.load( child, conditionSchema, context, encounter._id.c_str() ) && bValid;
            for ( const AIDirectorEncounterDef& other : pool._listEncounter )
            {
                if ( other._id == encounter._id )
                {
                    context.addError( "AIDirectorProfile.PoolListsTwice", "pool '%#' lists '%#' twice", pool._id.c_str(), encounter._id.c_str() );
                    bValid = false;
                }
            }
            pool._listEncounter.push_back( encounter );
        }
        if ( pool._listEncounter.empty() )
        {
            context.addError( "AIDirectorProfile.PoolNoEncounter", "pool '%#' has no <Encounter>", pool._id.c_str() );
            bValid = false;
        }
        for ( const AIDirectorPoolDef& other : _listPool )
        {
            if ( other._id == pool._id )
            {
                context.addError( "AIDirectorProfile.PoolDeclaredTwice", "pool '%#' is declared twice", pool._id.c_str() );
                bValid = false;
            }
        }
        _listPool.push_back( pool );
        return bValid;
    }

    bool AIDirectorProfile::validatePacingNames( const vector<hashed_string>& listPacing, const hashed_string& ownerID, ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const hashed_string& phaseID : listPacing )
        {
            if ( findPhaseIndex( phaseID ).has_value() )
                continue;
            context.addError( "AI.DirectorPacingPhaseUnknown", "'%#' names an unknown pacing phase '%#'", ownerID.c_str(), phaseID.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool AIDirectorProfile::resolveReferences( ValidationContext& context )
    {
        bool bValid = true;
        if ( _listPhase.empty() )
        {
            context.addError( "AI.DirectorNoPhase", "no <Phase>" );
            return false;
        }
        _startPhaseIndex = _startPhase.empty() ? optional<int32>{ 0 } : findPhaseIndex( _startPhase );
        if ( _startPhaseIndex.has_value() == false )
        {
            context.addError( "AI.DirectorStartPhaseUnknown", "start phase '%#' is not a <Phase>", _startPhase.c_str() );
            bValid = false;
        }
        // 단계 이름은 나가는 길 · 풀 · 항목이 가리킨다 — 모르는 이름은 쓰는 쪽에서 조용히 "늘 거짓" 이 되므로 여기서 막는다.
        for ( AIDirectorPhaseDef& phase : _listPhase )
        {
            for ( AIDirectorExitDef& exit : phase._listExit )
            {
                exit._toIndex = findPhaseIndex( exit._to );
                if ( exit._toIndex.has_value() )
                    continue;
                context.addError( "AI.DirectorExitPhaseUnknown", "phase '%#' exits to an unknown phase '%#'", phase._id.c_str(), exit._to.c_str() );
                bValid = false;
            }
        }
        for ( AIDirectorPoolDef& pool : _listPool )
        {
            bValid = validatePacingNames( pool._listPacing, pool._id, context ) && bValid;
            for ( const AIDirectorEncounterDef& encounter : pool._listEncounter )
            {
                bValid = validatePacingNames( encounter._listPacing, encounter._id, context ) && bValid;
            }
            if ( pool._trigger == AIDirectorPoolTrigger::PhaseEnter )
            {
                pool._phaseIndex = findPhaseIndex( pool._phase );
                if ( pool._phaseIndex.has_value() == false )
                {
                    context.addError( "AIDirectorProfile.PoolWaitsUnknownPhase", "pool '%#' waits for an unknown phase '%#'", pool._id.c_str(), pool._phase.c_str() );
                    bValid = false;
                }
            }
            if ( pool._needSignal.empty() == false && findSignalIndex( pool._needSignal ).has_value() == false )
            {
                context.addError( "AI.DirectorPoolSignalUnknown", "pool '%#' reads an unknown signal '%#'", pool._id.c_str(), pool._needSignal.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }
} // namespace sw

namespace sw
{
    /**
     * `AIDirectorProfile` 의 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다).
     * 감독이 국면 · 풀 번호로 읽으므로 다시 읽기는 떼어 낸다(`Detach`).
     */
    SW_MODULE_SHARED_ASSET_CACHE( AIDirector, AIDirectorProfile, SW_GF_API,
                                  AIDirectorProfile::kAssetType.withLoader( AssetTypeLoader::of<AIDirectorProfile>( MemoryTag::Game ) ) );
} // namespace sw
