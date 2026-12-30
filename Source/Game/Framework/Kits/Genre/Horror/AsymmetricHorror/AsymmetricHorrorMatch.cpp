#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct AsymmetricHorrorMatchInternal
        {
            static constexpr uint32   kMinSurvivorStateBytes  = 72; ///< 원소 하나가 적어도 차지하는 바이트(깨진 개수를 읽기 전에 거른다) — 생존자는 위치(12) + 실수 · 타이머 · 정수 칸(60)
            static constexpr uint32   kMinHookStateBytes      = 12;
            static constexpr uint32   kMinPalletStateBytes    = 13;
            static constexpr uint32   kMinLockerStateBytes    = 16;
            static constexpr uint32   kMinWindowStateBytes    = 20;
            static constexpr uint32   kMinGeneratorStateBytes = 14;
            static constexpr uint32   kMinGateStateBytes      = 12;
            static constexpr Duration kNeverReviveTime        = Duration::fromSeconds( 1000000000 ); ///< 빈사 회복은 치료 진행이 정하므로, HealthStateMachine 의 부활 시계는 멈춤용으로만 쓴다
            static constexpr uint32   kHealSeedMix            = RandomMix::kFinalMixMultiplier0;
            static constexpr uint32   kGateSeedMix            = RandomMix::kFinalMixMultiplier1;
            static constexpr float32  kTiny                   = 1.0e-5f;

            /** @brief 창틀 건너편을 반환합니다. 창틀을 사이에 두고 마주 보는 위치입니다. */
            static float3 computeVaultExit( const float3& from, const float3& window )
            {
                return ( window * 2.0f - from ).getHorizontal();
            }
            static constexpr uint32 kGeneratorSeedMix = RandomMix::kGoldenRatio32;
        };
    } // namespace

    /** @brief 생존자 상태마다의 성질 · 저장 검사 · 걸음입니다. 상태를 더하면 여기 한 줄을 더하고, 빠지면 컴파일되지 않습니다. */
    struct AsymmetricHorrorMatch::SurvivorStateOps
    {
        struct Row
        {
            uint8 _bOnFeet;                                                                                         ///< 서서 움직이고 일할 수 있다
            uint8 _bHelpless;                                                                                       ///< 판에 남아 있지만 스스로 빠져나오지 못한다(붕괴가 느려진다)
            bool ( *_isBodyValid )( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& rules ); ///< 체력 · 갈고리 단계가 이 상태와 맞는가
            bool ( *_step )( AsymmetricHorrorMatch& self, int32 survivorIndex, StepSeconds step );                  ///< 한 걸음이다. 판을 떠났으면 false 를 돌려준다
        };

        static bool isHealthyBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& )
        {
            return survivor._healthStateMachine.isAlive() && survivor._healthStateMachine.getHealth() >= 2.0f;
        }

        static bool isInjuredBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& )
        {
            return survivor._healthStateMachine.isAlive() && survivor._healthStateMachine.getHealth() < 2.0f;
        }

        static bool isDownedBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& ) { return survivor._healthStateMachine.isDowned(); }

        static bool isHookedBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& rules )
        {
            return survivor._healthStateMachine.isDowned() && 1 <= survivor._hookStage && survivor._hookStage < rules._hook._stages;
        }

        static bool isDeadBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& ) { return survivor._healthStateMachine.isDead(); }

        static bool isAliveBody( const AsymmetricHorrorSurvivor& survivor, const AsymmetricHorrorRules& ) { return survivor._healthStateMachine.isAlive(); }

        /** @brief 체력 상태를 흘리고 그 결과를 생존자 상태로 옮깁니다. */
        static bool stepHealth( AsymmetricHorrorMatch& self, int32 survivorIndex, StepSeconds step )
        {
            AsymmetricHorrorSurvivor& survivor = self._listSurvivor[static_cast<size_t>( survivorIndex )];
            survivor._healthStateMachine.update( step );
            survivor._healthStateMachine.discardEvents();
            if ( survivor._healthStateMachine.isDead() )
            {
                self.sacrifice( survivorIndex, true ); // 출혈사
                return false;
            }
            if ( survivor._healthStateMachine.isDowned() )
                survivor._state = SurvivorState::Dying;
            else if ( survivor._healthStateMachine.getHealth() >= 2.0f )
                survivor._state = SurvivorState::Healthy;
            else
                survivor._state = SurvivorState::Injured;
            return true;
        }

        static bool stepCarried( AsymmetricHorrorMatch& self, int32 survivorIndex, StepSeconds step )
        {
            AsymmetricHorrorSurvivor&    survivor = self._listSurvivor[static_cast<size_t>( survivorIndex )];
            const AsymmetricHorrorRules& rules    = self._pCatalog->getRules();
            if ( survivor._bWiggling == SW_TRUE )
                survivor._wiggleProgress += step.count() / rules._hook._wiggleTime.toSecondsFloat32();
            if ( survivor._wiggleProgress >= 1.0f )
            {
                self.pushEvent( AsymmetricHorrorEvent::Type::WiggledFree, survivorIndex, nullopt, 0.0f, survivor._position );
                self.dropCarried( true, rules._hook._wiggleStunTime );
            }
            return true;
        }

        static bool stepHooked( AsymmetricHorrorMatch& self, int32 survivorIndex, StepSeconds step )
        {
            AsymmetricHorrorSurvivor&    survivor    = self._listSurvivor[static_cast<size_t>( survivorIndex )];
            const AsymmetricHorrorRules& rules       = self._pCatalog->getRules();
            const bool                   bStageEnded = survivor._hookStageRemaining.updateRepeat( step, rules._hook._stageTime, true ); // 늦음을 다음 단계에서 뺀다
            if ( survivor._hookStage >= 2 )
            {
                // 몸부림 단계에서는 멈추면 희생이 앞당겨진다.
                survivor._struggleIdle = survivor._bStruggling == SW_TRUE ? 0.0f : survivor._struggleIdle + step.count();
                if ( survivor._struggleIdle > rules._hook._struggleGrace.toSecondsFloat32() )
                {
                    self.sacrifice( survivorIndex, false );
                    return false;
                }
            }
            if ( bStageEnded == false )
                return true;
            survivor._hookStage += 1;
            if ( survivor._hookStage >= rules._hook._stages )
            {
                self.sacrifice( survivorIndex, false );
                return false;
            }
            survivor._struggleIdle = 0.0f;
            self.pushEvent( AsymmetricHorrorEvent::Type::HookStageAdvanced, survivorIndex, nullopt, static_cast<float32>( survivor._hookStage ), survivor._position );
            return true;
        }

        static bool stepGone( AsymmetricHorrorMatch&, int32, StepSeconds ) { return false; }

        static const Row& getRow( SurvivorState state )
        {
            static constexpr EnumArray<SurvivorState, Row> kArrRow = EnumArray<SurvivorState, Row>::makeKeyed( {
                {   SurvivorState::Healthy, { SW_TRUE, SW_FALSE, &SurvivorStateOps::isHealthyBody, &SurvivorStateOps::stepHealth }},
                {   SurvivorState::Injured, { SW_TRUE, SW_FALSE, &SurvivorStateOps::isInjuredBody, &SurvivorStateOps::stepHealth }},
                {     SurvivorState::Dying,  { SW_FALSE, SW_TRUE, &SurvivorStateOps::isDownedBody, &SurvivorStateOps::stepHealth }},
                {   SurvivorState::Carried, { SW_FALSE, SW_TRUE, &SurvivorStateOps::isDownedBody, &SurvivorStateOps::stepCarried }},
                {    SurvivorState::Hooked,  { SW_FALSE, SW_TRUE, &SurvivorStateOps::isHookedBody, &SurvivorStateOps::stepHooked }},
                {SurvivorState::Sacrificed,     { SW_FALSE, SW_FALSE, &SurvivorStateOps::isDeadBody, &SurvivorStateOps::stepGone }},
                {   SurvivorState::Escaped,    { SW_FALSE, SW_FALSE, &SurvivorStateOps::isAliveBody, &SurvivorStateOps::stepGone }},
            } );
            return kArrRow[state];
        }
    };

    /** @brief 생존자가 하는 일마다의 진행 · 정리 · 저장 검사입니다. 일을 더하면 여기 한 줄을 더하고, 빠지면 컴파일되지 않습니다. 필요 없는 칸은 비웁니다. */
    struct AsymmetricHorrorMatch::SurvivorActivityOps
    {
        struct Row
        {
            InteractionProgress* ( *_findProgress )( AsymmetricHorrorMatch& self, int32 target );             ///< 이 일이 쌓는 진행이다(없으면 비운다)
            void ( *_onSkillCheck )( AsymmetricHorrorMatch& self, int32 target );                             ///< 스킬 체크 응답 뒤 진행의 이벤트를 처리한다(판정기가 없으면 비운다)
            void ( *_onLeave )( AsymmetricHorrorMatch& self, int32 survivorIndex, int32 target );             ///< 진행에서 빠지는 것 말고 더 정리할 것이다
            bool ( *_isTargetValid )( const AsymmetricHorrorMatch& self, int32 survivorIndex, int32 target ); ///< 읽은 상태의 대상이 이 일과 맞는가
        };

        static InteractionProgress* findRepairProgress( AsymmetricHorrorMatch& self, int32 target )
        {
            GeneratorState* const pGen = VectorUtil::findAt( self._listGenerator, target );
            return pGen != nullptr ? &pGen->_progress : nullptr;
        }

        static InteractionProgress* findHealProgress( AsymmetricHorrorMatch& self, int32 target )
        {
            AsymmetricHorrorSurvivor* const pPatient = VectorUtil::findAt( self._listSurvivor, target );
            return pPatient != nullptr ? &pPatient->_healing : nullptr;
        }

        static InteractionProgress* findGateProgress( AsymmetricHorrorMatch& self, int32 target )
        {
            Gate* const pGate = VectorUtil::findAt( self._listGate, target );
            return pGate != nullptr ? &pGate->_progress : nullptr;
        }

        static void settleRepair( AsymmetricHorrorMatch& self, int32 target ) { self.settleGenerator( target ); }

        static void settleHeal( AsymmetricHorrorMatch& self, int32 target ) { self.settleHealing( target ); }

        static void leaveHeal( AsymmetricHorrorMatch& self, int32, int32 target )
        {
            AsymmetricHorrorSurvivor* const pPatient = VectorUtil::findAt( self._listSurvivor, target );
            if ( pPatient != nullptr && pPatient->_healing.getParticipantCount() == 0 )
                pPatient->_healthStateMachine.stopRevive(); // 아무도 치료하지 않으면 다시 피를 흘린다
        }

        static void leaveVault( AsymmetricHorrorMatch& self, int32 survivorIndex, int32 ) { self._listSurvivor[static_cast<size_t>( survivorIndex )]._vaultRemaining.clear(); }

        static void leaveLocker( AsymmetricHorrorMatch& self, int32, int32 target )
        {
            Locker* const pLocker = VectorUtil::findAt( self._listLocker, target );
            if ( pLocker != nullptr )
                pLocker->_occupant = constant::InvalidIndex::kInt32;
        }

        static bool isNoTarget( const AsymmetricHorrorMatch&, int32, int32 target ) { return target == constant::InvalidIndex::kInt32; }

        /** @brief 끝나지 않은 진행에 이 생존자가 붙어 있는지 봅니다. */
        static bool isOpenJob( const AsymmetricHorrorMatch& self, int32 survivorIndex, int32 )
        {
            const InteractionProgress* const pProgress = self.findActivityProgress( survivorIndex );
            return pProgress != nullptr && pProgress->isCompleted() == false && pProgress->hasParticipant( static_cast<uint32>( survivorIndex ) );
        }

        static bool isHealJob( const AsymmetricHorrorMatch& self, int32 survivorIndex, int32 target )
        {
            const InteractionProgress* const pProgress = self.findActivityProgress( survivorIndex );
            return target != survivorIndex && pProgress != nullptr && pProgress->hasParticipant( static_cast<uint32>( survivorIndex ) );
        }

        static bool isWindowTarget( const AsymmetricHorrorMatch& self, int32, int32 target ) { return VectorUtil::isValidIndex( self._listWindow, target ); }

        static bool isOwnLocker( const AsymmetricHorrorMatch& self, int32 survivorIndex, int32 target )
        {
            const Locker* const pLocker = VectorUtil::findAt( self._listLocker, target );
            return pLocker != nullptr && pLocker->_occupant == survivorIndex;
        }

        static const Row& getRow( SurvivorActivity activity )
        {
            using Ops                                                 = SurvivorActivityOps;
            static constexpr EnumArray<SurvivorActivity, Row> kArrRow = EnumArray<SurvivorActivity, Row>::makeKeyed( {
                {       SurvivorActivity::None,                                { nullptr, nullptr, nullptr, &Ops::isNoTarget }},
                {  SurvivorActivity::Repairing,     { &Ops::findRepairProgress, &Ops::settleRepair, nullptr, &Ops::isOpenJob }},
                {    SurvivorActivity::Healing, { &Ops::findHealProgress, &Ops::settleHeal, &Ops::leaveHeal, &Ops::isHealJob }},
                {SurvivorActivity::OpeningGate,                  { &Ops::findGateProgress, nullptr, nullptr, &Ops::isOpenJob }},
                {   SurvivorActivity::Vaulting,                   { nullptr, nullptr, &Ops::leaveVault, &Ops::isWindowTarget }},
                {   SurvivorActivity::InLocker,                     { nullptr, nullptr, &Ops::leaveLocker, &Ops::isOwnLocker }},
            } );
            return kArrRow[activity];
        }
    };

    bool AsymmetricHorrorSurvivor::isOnFeet() const
    {
        return AsymmetricHorrorMatch::SurvivorStateOps::getRow( _state )._bOnFeet == SW_TRUE;
    }

    bool AsymmetricHorrorSurvivor::isHelpless() const
    {
        return AsymmetricHorrorMatch::SurvivorStateOps::getRow( _state )._bHelpless == SW_TRUE;
    }

    AsymmetricHorrorMatch::AsymmetricHorrorMatch( const AsymmetricHorrorMatchRules& settings, const AsymmetricHorrorRulesCatalog& catalog, const AsymmetricHorrorKillerDef& killer )
        : _settings{ settings }
        , _listSurvivor{}
        , _listGenerator{}
        , _listGate{}
        , _listWindow{}
        , _listHook{}
        , _listPallet{}
        , _listLocker{}
        , _eventBuffer{}
        , _listInteractionScratch{}
        , _match{}
        , _pCatalog{ &catalog }
        , _bStarted{ SW_FALSE }
        , _timer{ settings._fixedStep, constant::time::kDefaultMaxFrameSeconds }
    {
        _match.initialize( MatchRules{}, StepSeconds{ _settings._fixedStep } );
        _killer._pDef = &killer;
    }

    optional<AsymmetricHorrorMatch> AsymmetricHorrorMatch::make( const AsymmetricHorrorMatchRules& settings, const AsymmetricHorrorRulesCatalog& catalog )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "AsymmetricHorrorMatch" ) == false )
            return nullopt;
        const AsymmetricHorrorKillerDef* const pKiller = catalog.findKiller( settings._killerID );
        if ( pKiller == nullptr )
        {
            SW_LOG_WARNING_ID( "AsymmetricHorrorMatch.UnknownKiller", "unknown killer '%#'", settings._killerID.c_str() );
            return nullopt;
        }
        return optional<AsymmetricHorrorMatch>( AsymmetricHorrorMatch{ settings, catalog, *pKiller } );
    }

    expected<int32> AsymmetricHorrorMatch::addSurvivor( const float3& position )
    {
        if ( _bStarted == SW_TRUE )
            return unexpected( Error{ Error::Type::InvalidArgument, "the match has started" } );
        const AsymmetricHorrorRules& rules = _pCatalog->getRules();
        const int32                  index = static_cast<int32>( _listSurvivor.size() );

        HealthRules healthMachine;
        healthMachine._maxHealth               = 2.0f;
        healthMachine._bDownedEnabled          = SW_TRUE;
        healthMachine._downedHealth            = rules._bleedoutTime.toSecondsFloat32();
        healthMachine._bleedoutRate            = 1.0f;
        healthMachine._reviveTime              = AsymmetricHorrorMatchInternal::kNeverReviveTime;
        healthMachine._invulnerableAfterRevive = Duration::zero();
        healthMachine._bDamageInterruptsRevive = SW_FALSE;

        InteractionRules heal;
        heal._duration             = rules._heal._time;
        heal._listParticipantScale = rules._heal._listScale;
        heal._gradeBonus           = rules._skillCheck._bonus;
        heal._skillCheckInterval   = rules._heal._skillCheckInterval;
        heal._skillCheckLeadTime   = rules._skillCheck._leadTime;
        heal._skillCheckPenalty    = rules._skillCheck._failPenalty;
        heal._maxParticipants      = rules._heal._maxHealers;

        AsymmetricHorrorSurvivor survivor;
        if ( survivor._healthStateMachine.initialize( healthMachine ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the survivor health settings are out of range" } );
        if ( survivor._healing.initialize( heal, &_pCatalog->getJudge(), DeterministicRandom32::deriveSeed( _settings._seed, static_cast<uint32>( index + 1 ) * AsymmetricHorrorMatchInternal::kHealSeedMix ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the heal settings are out of range" } );
        survivor._position = position.getHorizontal();
        _listSurvivor.push_back( survivor );
        return index;
    }

    void AsymmetricHorrorMatch::setKillerPosition( const float3& position )
    {
        _killer._position = position.getHorizontal();
    }

    expected<int32> AsymmetricHorrorMatch::addGenerator( const float3& position )
    {
        GeneratorState generator;
        generator._position = position.getHorizontal();
        _listGenerator.push_back( generator );
        const int32 index = static_cast<int32>( _listGenerator.size() ) - 1;
        if ( configureGenerator( index, false ) == false )
        {
            _listGenerator.pop_back(); // 수리 규칙이 범위 밖이면 발전기를 세우지 않는다
            return unexpected( Error{ Error::Type::InvalidArgument, "the repair settings are out of range" } );
        }
        return index;
    }

    int32 AsymmetricHorrorMatch::addHook( const float3& position )
    {
        _listHook.push_back( position.getHorizontal() );
        return static_cast<int32>( _listHook.size() ) - 1;
    }

    int32 AsymmetricHorrorMatch::addPallet( const float3& position )
    {
        Pallet pallet;
        pallet._position = position.getHorizontal();
        _listPallet.push_back( pallet );
        return static_cast<int32>( _listPallet.size() ) - 1;
    }

    int32 AsymmetricHorrorMatch::addWindow( const float3& position )
    {
        Window window;
        window._position = position.getHorizontal();
        _listWindow.push_back( window );
        return static_cast<int32>( _listWindow.size() ) - 1;
    }

    int32 AsymmetricHorrorMatch::addLocker( const float3& position )
    {
        Locker locker;
        locker._position = position.getHorizontal();
        _listLocker.push_back( locker );
        return static_cast<int32>( _listLocker.size() ) - 1;
    }

    expected<int32> AsymmetricHorrorMatch::addGate( const float3& position )
    {
        const AsymmetricHorrorRules& rules = _pCatalog->getRules();
        InteractionRules             config;
        config._duration        = rules._endgame._gateTime;
        config._maxParticipants = 1;
        Gate gate;
        gate._position    = position.getHorizontal();
        const int32 index = static_cast<int32>( _listGate.size() );
        if ( gate._progress.initialize( config, nullptr, DeterministicRandom32::deriveSeed( _settings._seed, static_cast<uint32>( index + 1 ) * AsymmetricHorrorMatchInternal::kGateSeedMix ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the gate time is out of range" } ); // 규칙의 문 시간이 범위 밖이다 - 진행 도구가 이유를 남겼다
        _listGate.push_back( gate );
        return index;
    }

    void AsymmetricHorrorMatch::setHatchPosition( const float3& position )
    {
        _hatchPosition = position.getHorizontal();
        _bHatchPlaced  = SW_TRUE;
    }

    void AsymmetricHorrorMatch::start()
    {
        if ( _bStarted == SW_TRUE )
            return;
        _match.initialize( makeMatchRules(), StepSeconds{ _settings._fixedStep } );
        _survivorTeam = _match.addTeam( hashed_string( "Survivors" ) );
        _killerTeam   = _match.addTeam( hashed_string( "Killer" ) );
        for ( AsymmetricHorrorSurvivor& survivor : _listSurvivor )
        {
            survivor._participant = _match.addParticipant( _survivorTeam, hashed_string( "Survivor" ) ).value(); // 팀은 바로 위에서 만들었다
        }
        _killer._participant = _match.addParticipant( _killerTeam, hashed_string( "Killer" ) ).value();
        _match.start();
        _bStarted = SW_TRUE;
    }

    void AsymmetricHorrorMatch::update( GameSeconds frameTime )
    {
        if ( _bStarted == SW_FALSE )
            return;
        for ( const StepSeconds stepTime : _timer.consume( frameTime ) )
        {
            step( stepTime );
        }
    }

    // --- 읽기 ------------------------------------------------------------------------------------

    float32 AsymmetricHorrorMatch::computeHeartbeat( int32 survivor ) const
    {
        const bool bNoHeartbeat = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || _killer._pDef->_terrorRadius <= 0.0f;
        if ( bNoHeartbeat )
            return 0.0f;
        const float32 radius = _killer._pDef->_terrorRadius * ( _killer._abilityRemaining.isActive() ? _killer._pDef->_abilityTerrorScale : 1.0f );
        if ( radius <= 0.0f )
            return 0.0f; // 능력이 심장 소리를 끈다
        const float32 distance = float3::getHorizontalDistance( _killer._position, _listSurvivor[static_cast<size_t>( survivor )]._position );
        return MathUtil::saturate( 1.0f - distance / radius );
    }

    float32 AsymmetricHorrorMatch::computeSurvivorSpeed( int32 survivor ) const
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) == false )
            return 0.0f;
        const AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        const AsymmetricHorrorRules&    rules  = _pCatalog->getRules();
        if ( target._state == SurvivorState::Dying )
            return rules._crawlSpeed;
        if ( target.canAct() == false || target.isHidden() )
            return 0.0f;
        return rules._survivorSpeed * ( target._hasteRemaining.isActive() ? rules._hitHasteScale : 1.0f );
    }

    float32 AsymmetricHorrorMatch::computeKillerSpeed() const
    {
        if ( _killer.canAct() == false )
            return 0.0f;
        float32 speed = _pCatalog->getRules()._survivorSpeed * _killer._pDef->_speedRatio;
        if ( _killer._attackCooldown.isActive() )
            speed *= _killer._pDef->_cooldownSpeedScale;
        if ( _killer._carrying >= 0 )
            speed *= _killer._pDef->_carrySpeedScale;
        if ( _killer._abilityRemaining.isActive() )
            speed *= _killer._pDef->_abilitySpeedScale;
        return speed;
    }

    void AsymmetricHorrorMatch::collectKillerStimuli( vector<AIStimulus>& outListStimulusEntry ) const
    {
        outListStimulusEntry.clear();
        for ( int32 index = 0; index < getSurvivorCount(); ++index )
        {
            const AsymmetricHorrorSurvivor& survivor = _listSurvivor[static_cast<size_t>( index )];
            const bool                      bVisible = survivor.isStanding() && survivor._state != SurvivorState::Carried && survivor.isHidden() == false;
            if ( bVisible == false )
                continue;
            const uint64 id = static_cast<uint64>( index ) + 1;
            outListStimulusEntry.push_back( AIStimulus::makeSight( survivor._position, id ) );
            if ( survivor._noiseRemaining.isActive() && survivor._noiseRadius > 0.0f )
                outListStimulusEntry.push_back( AIStimulus::makeHearing( survivor._position, id, survivor._noiseRadius ) );
        }
    }

    const InteractionProgress* AsymmetricHorrorMatch::findActivityProgress( int32 survivor ) const
    {
        return const_cast<AsymmetricHorrorMatch*>( this )->findActivityProgressMutable( survivor );
    }

    const AsymmetricHorrorMatch::GeneratorState* AsymmetricHorrorMatch::findGenerator( int32 generator ) const
    {
        return VectorUtil::findAt( _listGenerator, generator );
    }

    const AsymmetricHorrorSurvivor* AsymmetricHorrorMatch::findSurvivor( int32 survivor ) const
    {
        return VectorUtil::findAt( _listSurvivor, survivor );
    }

    const AsymmetricHorrorMatch::Gate* AsymmetricHorrorMatch::findGate( int32 gate ) const
    {
        return VectorUtil::findAt( _listGate, gate );
    }

    const AsymmetricHorrorMatch::Window* AsymmetricHorrorMatch::findWindow( int32 window ) const
    {
        return VectorUtil::findAt( _listWindow, window );
    }

    PalletState AsymmetricHorrorMatch::getPalletState( int32 pallet ) const
    {
        const Pallet* const pPallet = VectorUtil::findAt( _listPallet, pallet );
        return pPallet != nullptr ? pPallet->_state : PalletState::Broken;
    }

    float32 AsymmetricHorrorMatch::getInteractRange() const
    {
        return _pCatalog->getRules()._interactRange;
    }

    int32 AsymmetricHorrorMatch::countRemainingGenerators() const
    {
        if ( _bGatesPowered == SW_TRUE )
            return 0;
        return _pCatalog->getRules()._generatorsRequired - _completedGeneratorCount;
    }

    int32 AsymmetricHorrorMatch::countStandingSurvivors() const
    {
        return ContainerUtil::countIf( _listSurvivor, []( const AsymmetricHorrorSurvivor& survivor )
        { return survivor.isStanding(); } );
    }

    void AsymmetricHorrorMatch::pollEvents( vector<AsymmetricHorrorEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    // --- 걸음 -------------------------------------------------------------------------------------

    bool AsymmetricHorrorMatch::isNear( const float3& from, const float3& to, float32 range ) const
    {
        return float3::getHorizontalDistance( from, to ) <= range;
    }

    void AsymmetricHorrorMatch::pushEvent( AsymmetricHorrorEvent::Type type, optional<int32> subject, optional<int32> target, float32 value, const float3& position )
    {
        AsymmetricHorrorEvent event;
        event._type     = type;
        event._subject  = subject;
        event._target   = target;
        event._value    = value;
        event._position = position;
        _eventBuffer.push( event );
    }

    // --- 생존자 행동 ------------------------------------------------------------------------------

    void AsymmetricHorrorMatch::moveSurvivor( int32 survivor, const float3& direction, float32 deltaTime )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || isMatchEnded() )
            return;
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        target._lastMoveSpeed            = 0.0f;
        const bool bCrawling             = target._state == SurvivorState::Dying;
        if ( target.canAct() == false && bCrawling == false )
            return;
        if ( target.isHidden() )
            return;
        const float3  move   = direction.getHorizontal().clampedToLength( 1.0f );
        const float32 length = move.getLength();
        if ( length <= AsymmetricHorrorMatchInternal::kTiny )
            return;
        leaveActivity( survivor );
        const float32 speed = computeSurvivorSpeed( survivor );
        target._position += move * ( speed * deltaTime );
        target._lastMoveSpeed = length * speed;
        releaseFarHealers( survivor );
    }

    bool AsymmetricHorrorMatch::startRepair( int32 survivor, int32 generator )
    {
        GeneratorState* const pGen                  = VectorUtil::findAt( _listGenerator, generator );
        const bool            bInvalidRepairRequest = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || pGen == nullptr || isMatchEnded();
        if ( bInvalidRepairRequest )
            return false;
        AsymmetricHorrorSurvivor& target        = _listSurvivor[static_cast<size_t>( survivor )];
        GeneratorState&           gen           = *pGen;
        const bool                bCannotRepair = target.canAct() == false || gen._bBlocked == SW_TRUE || gen._progress.isCompleted() ||
                                                  isNear( target._position, gen._position, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotRepair )
            return false;
        if ( target._activity == SurvivorActivity::Repairing && target._activityTarget == generator )
            return true;
        leaveActivity( survivor );
        if ( gen._bKicked == SW_TRUE && configureGenerator( generator, false ) == false ) // 누가 다시 붙으면 퇴행이 멈춘다
            return false;
        if ( gen._progress.join( static_cast<uint32>( survivor ) ) == false )
            return false;
        target._activity       = SurvivorActivity::Repairing;
        target._activityTarget = generator;
        return true;
    }

    bool AsymmetricHorrorMatch::startHeal( int32 healer, int32 patient )
    {
        const bool bInvalidHealRequest = VectorUtil::isValidIndex( _listSurvivor, healer ) == false || VectorUtil::isValidIndex( _listSurvivor, patient ) == false || healer == patient || isMatchEnded();
        if ( bInvalidHealRequest )
            return false;
        AsymmetricHorrorSurvivor& doctor      = _listSurvivor[static_cast<size_t>( healer )];
        AsymmetricHorrorSurvivor& target      = _listSurvivor[static_cast<size_t>( patient )];
        const bool                bHurt       = target._state == SurvivorState::Injured || target._state == SurvivorState::Dying;
        const bool                bCannotHeal = doctor.canAct() == false || bHurt == false || isNear( doctor._position, target._position, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotHeal )
            return false;
        if ( doctor._activity == SurvivorActivity::Healing && doctor._activityTarget == patient )
            return true;
        leaveActivity( healer );
        if ( target._healing.join( static_cast<uint32>( healer ) ) == false )
            return false;
        if ( target._state == SurvivorState::Dying )
            (void)target._healthStateMachine.startRevive( healer, 0.0f ); // 치료받는 동안 출혈이 멈춘다
        doctor._activity       = SurvivorActivity::Healing;
        doctor._activityTarget = patient;
        return true;
    }

    bool AsymmetricHorrorMatch::startOpenGate( int32 survivor, int32 gate )
    {
        Gate* const pExit               = VectorUtil::findAt( _listGate, gate );
        const bool  bInvalidGateRequest = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || pExit == nullptr || _bGatesPowered == SW_FALSE || isMatchEnded();
        if ( bInvalidGateRequest )
            return false;
        AsymmetricHorrorSurvivor& target          = _listSurvivor[static_cast<size_t>( survivor )];
        Gate&                     exit            = *pExit;
        const bool                bCannotOpenGate = target.canAct() == false || exit._progress.isCompleted() || isNear( target._position, exit._position, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotOpenGate )
            return false;
        leaveActivity( survivor );
        if ( exit._progress.join( static_cast<uint32>( survivor ) ) == false )
            return false;
        target._activity       = SurvivorActivity::OpeningGate;
        target._activityTarget = gate;
        return true;
    }

    void AsymmetricHorrorMatch::stopActivity( int32 survivor )
    {
        if ( findActivityProgressMutable( survivor ) != nullptr ) // 넘기와 숨기는 쌓는 진행이 없고, 멈춤으로 끝나지 않는다
            leaveActivity( survivor );
    }

    bool AsymmetricHorrorMatch::respondSkillCheck( int32 survivor, float32 pressTime )
    {
        InteractionProgress* pProgress = findActivityProgressMutable( survivor );
        if ( pProgress == nullptr || pProgress->respondSkillCheck( static_cast<uint32>( survivor ), pressTime ) == false )
            return false;
        // 보너스로 끝날 수 있다. 다음 걸음으로 미루면 끝난 발전기를 건너뛰어 완료 수가 오르지 않았고, 그 사이의 세이브는 완료 이벤트를 잃는다. 탈출구에는 판정기가 없다.
        const AsymmetricHorrorSurvivor& subject = _listSurvivor[static_cast<size_t>( survivor )];
        const SurvivorActivityOps::Row& row     = SurvivorActivityOps::getRow( subject._activity );
        if ( row._onSkillCheck != nullptr )
            row._onSkillCheck( *this, subject._activityTarget );
        return true;
    }

    bool AsymmetricHorrorMatch::rescue( int32 rescuer, int32 hooked )
    {
        const bool bInvalidRescueRequest = VectorUtil::isValidIndex( _listSurvivor, rescuer ) == false || VectorUtil::isValidIndex( _listSurvivor, hooked ) == false || rescuer == hooked || isMatchEnded();
        if ( bInvalidRescueRequest )
            return false;
        AsymmetricHorrorSurvivor& helper        = _listSurvivor[static_cast<size_t>( rescuer )];
        AsymmetricHorrorSurvivor& target        = _listSurvivor[static_cast<size_t>( hooked )];
        const bool                bCannotRescue = helper.canAct() == false || target._state != SurvivorState::Hooked ||
                                                  isNear( helper._position, target._position, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotRescue )
            return false;
        leaveActivity( rescuer );
        restoreInjured( target );
        target._hookStageRemaining.clear();
        target._struggleIdle = 0.0f;
        target._bStruggling  = SW_FALSE;
        pushEvent( AsymmetricHorrorEvent::Type::Rescued, rescuer, hooked, 0.0f, target._position );
        awardScore( helper._score, AsymmetricHorrorScoreAction::Rescue, 1.0f );
        return true;
    }

    bool AsymmetricHorrorMatch::dropPallet( int32 survivor, int32 pallet )
    {
        Pallet* const pPallet               = VectorUtil::findAt( _listPallet, pallet );
        const bool    bInvalidPalletRequest = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || pPallet == nullptr || isMatchEnded();
        if ( bInvalidPalletRequest )
            return false;
        AsymmetricHorrorSurvivor&    target            = _listSurvivor[static_cast<size_t>( survivor )];
        const AsymmetricHorrorRules& rules             = _pCatalog->getRules();
        const float3&                position          = pPallet->_position;
        const bool                   bCannotDropPallet = target.canAct() == false || pPallet->_state != PalletState::Upright || isNear( target._position, position, rules._interactRange ) == false;
        if ( bCannotDropPallet )
            return false;
        leaveActivity( survivor );
        pPallet->_state = PalletState::Dropped;
        pushEvent( AsymmetricHorrorEvent::Type::PalletDropped, survivor, pallet, 0.0f, position );
        if ( _killer._stunRemaining.isActive() == false && isNear( _killer._position, position, rules._pallet._stunRange ) )
        {
            // 판자에 맞은 살인마는 기절하고, 들고 있던 생존자를 떨어뜨린다.
            if ( _killer._carrying >= 0 )
                dropCarried( false, Duration::zero() );
            stunKiller( rules._pallet._stunTime );
            awardScore( target._score, AsymmetricHorrorScoreAction::PalletStun, 1.0f );
        }
        return true;
    }

    bool AsymmetricHorrorMatch::vault( int32 survivor, int32 window )
    {
        Window* const pFrame               = VectorUtil::findAt( _listWindow, window );
        const bool    bInvalidVaultRequest = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || pFrame == nullptr || isMatchEnded();
        if ( bInvalidVaultRequest )
            return false;
        AsymmetricHorrorSurvivor&    target       = _listSurvivor[static_cast<size_t>( survivor )];
        Window&                      frame        = *pFrame;
        const AsymmetricHorrorRules& rules        = _pCatalog->getRules();
        const bool                   bCannotVault = target.canAct() == false || frame._blockedRemaining.isActive() || isNear( target._position, frame._position, rules._interactRange ) == false;
        if ( bCannotVault )
            return false;
        leaveActivity( survivor );
        const bool bFast       = target._lastMoveSpeed >= rules._survivorSpeed * rules._window._fastSpeedRatio;
        target._activity       = SurvivorActivity::Vaulting;
        target._activityTarget = window;
        target._vaultRemaining.start( bFast ? rules._window._fastTime : rules._window._mediumTime );
        target._vaultExit = AsymmetricHorrorMatchInternal::computeVaultExit( target._position, frame._position );
        pushEvent( AsymmetricHorrorEvent::Type::Vaulted, survivor, window, bFast ? 1.0f : 0.0f, frame._position );
        awardScore( target._score, AsymmetricHorrorScoreAction::Vault, 1.0f );
        if ( bFast )
            makeNoise( survivor, rules._window._noiseRadius, frame._position );

        // 추격 중(위협 반경 안) 같은 창을 여러 번 넘으면 창이 막힌다.
        if ( isNear( _killer._position, frame._position, _killer._pDef->_terrorRadius ) )
        {
            ++frame._chaseVaultCount;
            if ( frame._chaseVaultCount >= rules._window._blockCount )
            {
                frame._chaseVaultCount = 0;
                frame._blockedRemaining.start( rules._window._blockTime );
                pushEvent( AsymmetricHorrorEvent::Type::WindowBlocked, survivor, window, rules._window._blockTime.toSecondsFloat32(), frame._position );
            }
        }
        return true;
    }

    bool AsymmetricHorrorMatch::enterLocker( int32 survivor, int32 locker )
    {
        Locker* const pLocker               = VectorUtil::findAt( _listLocker, locker );
        const bool    bInvalidLockerRequest = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || pLocker == nullptr || isMatchEnded();
        if ( bInvalidLockerRequest )
            return false;
        AsymmetricHorrorSurvivor& target             = _listSurvivor[static_cast<size_t>( survivor )];
        const float3&             position           = pLocker->_position;
        const bool                bCannotEnterLocker = target.canAct() == false || pLocker->_occupant >= 0 || isNear( target._position, position, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotEnterLocker )
            return false;
        leaveActivity( survivor );
        pLocker->_occupant     = survivor;
        target._activity       = SurvivorActivity::InLocker;
        target._activityTarget = locker;
        target._position       = position;
        return true;
    }

    void AsymmetricHorrorMatch::exitLocker( int32 survivor )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) && _listSurvivor[static_cast<size_t>( survivor )].isHidden() )
            leaveActivity( survivor );
    }

    bool AsymmetricHorrorMatch::escape( int32 survivor )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || isMatchEnded() )
            return false;
        AsymmetricHorrorSurvivor&    target = _listSurvivor[static_cast<size_t>( survivor )];
        const AsymmetricHorrorRules& rules  = _pCatalog->getRules();
        if ( target.canAct() == false )
            return false;
        bool bThroughHatch = false;
        bool bCanLeave     = false;
        for ( const Gate& gate : _listGate )
        {
            bCanLeave = bCanLeave || ( gate._progress.isCompleted() && isNear( target._position, gate._position, rules._interactRange ) );
        }
        const bool bCanLeaveThroughHatch = bCanLeave == false && _bHatchOpen == SW_TRUE && isNear( target._position, _hatchPosition, rules._interactRange );
        if ( bCanLeaveThroughHatch )
        {
            bCanLeave     = true;
            bThroughHatch = true;
        }
        if ( bCanLeave == false )
            return false;
        leaveActivity( survivor );
        releaseHealers( survivor, true );
        target._state = SurvivorState::Escaped;
        _match.eliminate( target._participant );
        _match.addScore( _survivorTeam, 1 );
        pushEvent( AsymmetricHorrorEvent::Type::Escaped, survivor, nullopt, bThroughHatch ? 1.0f : 0.0f, target._position );
        awardScore( target._score, AsymmetricHorrorScoreAction::Escape, 1.0f );
        resolveEnd();
        return true;
    }

    void AsymmetricHorrorMatch::setStruggling( int32 survivor, bool bStruggling )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) )
            _listSurvivor[static_cast<size_t>( survivor )]._bStruggling = bStruggling ? SW_TRUE : SW_FALSE;
    }

    void AsymmetricHorrorMatch::setWiggling( int32 survivor, bool bWiggling )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) )
            _listSurvivor[static_cast<size_t>( survivor )]._bWiggling = bWiggling ? SW_TRUE : SW_FALSE;
    }

    // --- 살인마 행동 ------------------------------------------------------------------------------

    void AsymmetricHorrorMatch::moveKiller( const float3& direction, float32 deltaTime )
    {
        const bool bKillerCannotMove = _killer._pDef == nullptr || _killer.canAct() == false || isMatchEnded();
        if ( bKillerCannotMove )
            return;
        const float3  move   = direction.getHorizontal().clampedToLength( 1.0f );
        const float32 length = move.getLength();
        if ( length <= AsymmetricHorrorMatchInternal::kTiny )
            return;
        _killer._forward = move / length;
        _killer._position += move * ( computeKillerSpeed() * deltaTime );
        syncCarriedPosition();
    }

    KillerAttackResult AsymmetricHorrorMatch::killerAttack()
    {
        const bool bKillerNotReady = _killer._pDef == nullptr || _killer.canAct() == false || _killer._carrying >= 0 || _killer._attackCooldown.isActive() || isMatchEnded();
        if ( bKillerNotReady )
            return KillerAttackResult::NotReady;
        const AsymmetricHorrorKillerDef& def    = *_killer._pDef;
        const float32                    minDot = MathUtil::cos( def._lungeAngle.radians() * 0.5f );
        int32                            victim = constant::InvalidIndex::kInt32;
        float32                          best   = MathUtil::kMaxFloat;
        for ( int32 index = 0; index < getSurvivorCount(); ++index )
        {
            const AsymmetricHorrorSurvivor& candidate = _listSurvivor[static_cast<size_t>( index )];
            if ( candidate.isOnFeet() == false || candidate.isHidden() )
                continue;
            const float32 distance = float3::getHorizontalDistance( _killer._position, candidate._position );
            if ( distance > def._lungeRange || distance >= best )
                continue;
            if ( distance > AsymmetricHorrorMatchInternal::kTiny )
            {
                const float3  toward = ( candidate._position - _killer._position ).getHorizontal() / distance;
                const float32 facing = toward._x * _killer._forward._x + toward._z * _killer._forward._z;
                if ( facing < minDot )
                    continue;
            }
            best   = distance;
            victim = index;
        }
        if ( victim < 0 )
        {
            _killer._attackCooldown.start( def._missCooldown );
            pushEvent( AsymmetricHorrorEvent::Type::Missed, nullopt, nullopt, 0.0f, _killer._position );
            return KillerAttackResult::Missed;
        }

        _killer._attackCooldown.start( def._hitCooldown );
        return hitSurvivor( victim );
    }

    KillerAttackResult AsymmetricHorrorMatch::hitSurvivor( int32 survivor )
    {
        const bool bCannotHit = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || isMatchEnded();
        if ( bCannotHit )
            return KillerAttackResult::NotReady;
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        if ( target.isOnFeet() == false )
            return KillerAttackResult::NotReady;
        leaveActivity( survivor );
        _match.reportDamage( _killer._participant, target._participant, 1.0f );
        (void)target._healthStateMachine.applyDamage( 1.0f ); // 결과는 아래 pollEvents 가 이벤트로 읽는다
        target._healthStateMachine.discardEvents();
        awardScore( _killer._score, AsymmetricHorrorScoreAction::Hit, 1.0f );
        if ( target._healthStateMachine.isDowned() )
        {
            target._state = SurvivorState::Dying;
            releaseHealers( survivor, true );
            pushEvent( AsymmetricHorrorEvent::Type::Downed, survivor, nullopt, 0.0f, target._position );
            return KillerAttackResult::Downed;
        }
        target._state = SurvivorState::Injured;
        target._hasteRemaining.start( _pCatalog->getRules()._hitHasteTime );
        pushEvent( AsymmetricHorrorEvent::Type::Hit, survivor, nullopt, 0.0f, target._position );
        return KillerAttackResult::Hit;
    }

    void AsymmetricHorrorMatch::placeKiller( const float3& position, const float3& lookAt )
    {
        setKillerPosition( position );
        _killer._forward = ( lookAt - position ).getHorizontal().normalizedOr( _killer._forward, AsymmetricHorrorMatchInternal::kTiny );
        syncCarriedPosition();
    }

    bool AsymmetricHorrorMatch::placeSurvivor( int32 survivor, const float3& position )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || isMatchEnded() )
            return false;
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        if ( target.isOnFeet() == false && target._state != SurvivorState::Dying )
            return false;
        leaveActivity( survivor );
        target._position = position.getHorizontal();
        releaseFarHealers( survivor );
        return true;
    }

    bool AsymmetricHorrorMatch::pickUp( int32 survivor )
    {
        const bool bCannotPickUp = VectorUtil::isValidIndex( _listSurvivor, survivor ) == false || _killer.canAct() == false || _killer._carrying >= 0 || isMatchEnded();
        if ( bCannotPickUp )
            return false;
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        if ( target._state != SurvivorState::Dying || isNear( _killer._position, target._position, _pCatalog->getRules()._interactRange ) == false )
            return false;
        releaseHealers( survivor, true );
        target._healthStateMachine.stopRevive();
        carrySurvivor( survivor );
        pushEvent( AsymmetricHorrorEvent::Type::PickedUp, survivor, nullopt, 0.0f, target._position );
        return true;
    }

    bool AsymmetricHorrorMatch::hookCarried( int32 hook )
    {
        const float3* const pHook       = VectorUtil::findAt( _listHook, hook );
        const bool          bCannotHook = _killer._carrying < 0 || pHook == nullptr || _killer.canAct() == false || isMatchEnded();
        if ( bCannotHook )
            return false;
        const AsymmetricHorrorRules& rules    = _pCatalog->getRules();
        const float3&                position = *pHook;
        if ( isNear( _killer._position, position, rules._interactRange ) == false )
            return false;
        const int32               survivor = _killer._carrying;
        AsymmetricHorrorSurvivor& target   = _listSurvivor[static_cast<size_t>( survivor )];
        _killer._carrying                  = constant::InvalidIndex::kInt32;
        target._position                   = position;
        target._hookStage += 1;
        target._hookStageRemaining.start( rules._hook._stageTime );
        target._struggleIdle = 0.0f;
        awardScore( _killer._score, AsymmetricHorrorScoreAction::Hook, 1.0f );
        pushEvent( AsymmetricHorrorEvent::Type::Hooked, survivor, hook, static_cast<float32>( target._hookStage ), position );
        if ( target._hookStage >= rules._hook._stages )
        {
            sacrifice( survivor, false ); // 마지막 걸림이면 바로 희생된다
            return true;
        }
        target._state = SurvivorState::Hooked;
        return true;
    }

    bool AsymmetricHorrorMatch::kickGenerator( int32 generator )
    {
        GeneratorState* const pGen                 = VectorUtil::findAt( _listGenerator, generator );
        const bool            bCannotKickGenerator = pGen == nullptr || _killer.canAct() == false || _killer._carrying >= 0 || isMatchEnded();
        if ( bCannotKickGenerator )
            return false;
        GeneratorState&              gen       = *pGen;
        const AsymmetricHorrorRules& rules     = _pCatalog->getRules();
        const bool                   bKickable = gen._progress.isCompleted() == false && gen._bBlocked == SW_FALSE && gen._bKicked == SW_FALSE && gen._progress.getProgress() > 0.0f &&
                                                 gen._progress.getParticipantCount() == 0;
        if ( bKickable == false || isNear( _killer._position, gen._position, rules._interactRange ) == false )
            return false;
        const float32 progress = MathUtil::max( 0.0f, gen._progress.getProgress() - rules._generator._kickPenalty );
        if ( configureGenerator( generator, true ) == false )
            return false;
        gen._progress.setProgress( progress );
        gen._bKicked = SW_TRUE;
        awardScore( _killer._score, AsymmetricHorrorScoreAction::Kick, 1.0f );
        pushEvent( AsymmetricHorrorEvent::Type::GeneratorKicked, nullopt, generator, progress, gen._position );
        return true;
    }

    bool AsymmetricHorrorMatch::breakPallet( int32 pallet )
    {
        const Pallet* const pPallet            = VectorUtil::findAt( _listPallet, pallet );
        const bool          bCannotBreakPallet = pPallet == nullptr || _killer.canAct() == false || isMatchEnded();
        if ( bCannotBreakPallet )
            return false;
        if ( pPallet->_state != PalletState::Dropped || isNear( _killer._position, pPallet->_position, _pCatalog->getRules()._interactRange ) == false )
            return false;
        _killer._busyRemaining.start( _pCatalog->getRules()._pallet._breakTime );
        _killer._breakingPallet = pallet;
        return true;
    }

    bool AsymmetricHorrorMatch::killerVault( int32 window )
    {
        const Window* const pFrame             = VectorUtil::findAt( _listWindow, window );
        const bool          bCannotKillerVault = pFrame == nullptr || _killer.canAct() == false || isMatchEnded();
        if ( bCannotKillerVault )
            return false;
        const Window& frame = *pFrame;
        if ( isNear( _killer._position, frame._position, _pCatalog->getRules()._interactRange ) == false )
            return false;
        _killer._busyRemaining.start( _pCatalog->getRules()._window._killerTime );
        _killer._busyExit  = AsymmetricHorrorMatchInternal::computeVaultExit( _killer._position, frame._position );
        _killer._bVaulting = SW_TRUE;
        pushEvent( AsymmetricHorrorEvent::Type::Vaulted, nullopt, window, 0.0f, frame._position );
        return true;
    }

    bool AsymmetricHorrorMatch::searchLocker( int32 locker )
    {
        const Locker* const pLocker             = VectorUtil::findAt( _listLocker, locker );
        const bool          bCannotSearchLocker = pLocker == nullptr || _killer.canAct() == false || _killer._carrying >= 0 || isMatchEnded();
        if ( bCannotSearchLocker )
            return false;
        const float3& position = pLocker->_position;
        if ( isNear( _killer._position, position, _pCatalog->getRules()._interactRange ) == false )
            return false;
        _killer._busyRemaining.start( _pCatalog->getRules()._locker._searchTime );
        const int32 occupant = pLocker->_occupant;
        if ( occupant < 0 )
            return false;

        // 숨은 생존자는 체력과 상관없이 바로 들린다.
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( occupant )];
        leaveActivity( occupant );
        releaseHealers( occupant, true );
        while ( target._healthStateMachine.isAlive() )
        {
            (void)target._healthStateMachine.applyDamage( 1.0f ); // 결과는 아래 pollEvents 가 이벤트로 읽는다
        }
        target._healthStateMachine.discardEvents();
        carrySurvivor( occupant );
        awardScore( _killer._score, AsymmetricHorrorScoreAction::LockerGrab, 1.0f );
        pushEvent( AsymmetricHorrorEvent::Type::LockerGrab, occupant, locker, 0.0f, position );
        pushEvent( AsymmetricHorrorEvent::Type::PickedUp, occupant, nullopt, 0.0f, position );
        return true;
    }

    bool AsymmetricHorrorMatch::closeHatch()
    {
        const bool bCannotCloseHatch = _bHatchOpen == SW_FALSE || _killer.canAct() == false || isMatchEnded() ||
                                       isNear( _killer._position, _hatchPosition, _pCatalog->getRules()._interactRange ) == false;
        if ( bCannotCloseHatch )
            return false;
        _bHatchOpen   = SW_FALSE;
        _bHatchClosed = SW_TRUE;
        pushEvent( AsymmetricHorrorEvent::Type::HatchClosed, nullopt, nullopt, 0.0f, _hatchPosition );
        if ( _bGatesPowered == SW_FALSE )
        {
            // 해치를 닫으면 탈출구에 전원이 들어오고 붕괴가 시작된다.
            _bGatesPowered = SW_TRUE;
            pushEvent( AsymmetricHorrorEvent::Type::GatesPowered, nullopt, nullopt, 0.0f, _hatchPosition );
        }
        startCollapse();
        return true;
    }

    bool AsymmetricHorrorMatch::useKillerAbility()
    {
        const bool bAbilityUnavailable = _killer._pDef == nullptr || _killer._pDef->_abilityDuration <= Duration::zero() || _killer.canAct() == false || _killer._abilityCooldown.isActive() || isMatchEnded();
        if ( bAbilityUnavailable )
            return false;
        _killer._abilityCooldown.start( _killer._pDef->_abilityCooldown );
        _killer._abilityRemaining.start( _killer._pDef->_abilityDuration );
        pushEvent( AsymmetricHorrorEvent::Type::KillerAbilityUsed, nullopt, nullopt, _killer._pDef->_abilityDuration.toSecondsFloat32(), _killer._position );
        return true;
    }

    InteractionProgress* AsymmetricHorrorMatch::findActivityProgressMutable( int32 survivor )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) == false )
            return nullptr;
        const AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
        const SurvivorActivityOps::Row& row    = SurvivorActivityOps::getRow( target._activity );
        return row._findProgress != nullptr ? row._findProgress( *this, target._activityTarget ) : nullptr;
    }

    // --- 상태 도우미 ------------------------------------------------------------------------------

    void AsymmetricHorrorMatch::releaseHealers( int32 patient, bool bResetProgress )
    {
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( patient )];
        for ( int32 healer = 0; healer < getSurvivorCount(); ++healer )
        {
            AsymmetricHorrorSurvivor& doctor = _listSurvivor[static_cast<size_t>( healer )];
            if ( doctor._activity == SurvivorActivity::Healing && doctor._activityTarget == patient )
            {
                (void)target._healing.leave( static_cast<uint32>( healer ) );
                doctor.clearActivity();
            }
        }
        if ( bResetProgress )
            target._healing.reset();
        _listInteractionScratch.clear();
        target._healing.pollEvents( _listInteractionScratch );
    }

    void AsymmetricHorrorMatch::releaseFarHealers( int32 patient )
    {
        const float3& position = _listSurvivor[static_cast<size_t>( patient )]._position;
        for ( int32 healer = 0; healer < getSurvivorCount(); ++healer )
        {
            const AsymmetricHorrorSurvivor& doctor  = _listSurvivor[static_cast<size_t>( healer )];
            const bool                      bTooFar = doctor._activity == SurvivorActivity::Healing && doctor._activityTarget == patient && isNear( doctor._position, position, _pCatalog->getRules()._interactRange ) == false;
            if ( bTooFar )
                leaveActivity( healer );
        }
    }

    void AsymmetricHorrorMatch::finishHeal( int32 patient )
    {
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( patient )];
        for ( int32 healer = 0; healer < getSurvivorCount(); ++healer )
        {
            const AsymmetricHorrorSurvivor& doctor = _listSurvivor[static_cast<size_t>( healer )];
            if ( doctor._activity == SurvivorActivity::Healing && doctor._activityTarget == patient )
                awardScore( _listSurvivor[static_cast<size_t>( healer )]._score, AsymmetricHorrorScoreAction::Heal, 1.0f );
        }
        releaseHealers( patient, true );
        if ( target._state == SurvivorState::Dying )
        {
            restoreInjured( target ); // 빈사에서 부상으로 돌아간다
        }
        else if ( target._state == SurvivorState::Injured )
        {
            (void)target._healthStateMachine.heal( 1.0f );
            target._state = SurvivorState::Healthy;
        }
        target._healthStateMachine.discardEvents();
        pushEvent( AsymmetricHorrorEvent::Type::Healed, nullopt, patient, static_cast<float32>( target._state ), target._position );
    }

    void AsymmetricHorrorMatch::restoreInjured( AsymmetricHorrorSurvivor& survivor )
    {
        survivor._healthStateMachine.respawn();
        (void)survivor._healthStateMachine.applyDamage( 1.0f ); // 결과는 아래 pollEvents 가 이벤트로 읽는다
        survivor._healthStateMachine.discardEvents();
        survivor._state          = SurvivorState::Injured;
        survivor._wiggleProgress = 0.0f;
        survivor._bWiggling      = SW_FALSE;
    }

    void AsymmetricHorrorMatch::sacrifice( int32 survivorIndex, bool bBledOut )
    {
        AsymmetricHorrorSurvivor& survivor = _listSurvivor[static_cast<size_t>( survivorIndex )];
        if ( survivor.isStanding() == false )
            return;
        leaveActivity( survivorIndex );
        releaseHealers( survivorIndex, true );
        if ( _killer._carrying == survivorIndex )
            _killer._carrying = constant::InvalidIndex::kInt32;
        survivor._healthStateMachine.kill( nullopt );
        survivor._healthStateMachine.discardEvents();
        survivor._state    = SurvivorState::Sacrificed;
        survivor._bBledOut = bBledOut ? SW_TRUE : SW_FALSE;
        _match.reportKill( survivor._participant, _killer._participant );
        awardScore( _killer._score, AsymmetricHorrorScoreAction::Sacrifice, 1.0f );
        pushEvent( AsymmetricHorrorEvent::Type::Sacrificed, survivorIndex, nullopt, bBledOut ? 1.0f : 0.0f, survivor._position );
        resolveEnd();
    }

    void AsymmetricHorrorMatch::carrySurvivor( int32 survivorIndex )
    {
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivorIndex )];
        target._state                    = SurvivorState::Carried;
        target._wiggleProgress           = 0.0f;
        target._position                 = _killer._position;
        _killer._carrying                = survivorIndex;
    }

    void AsymmetricHorrorMatch::syncCarriedPosition()
    {
        if ( _killer._carrying >= 0 )
            _listSurvivor[static_cast<size_t>( _killer._carrying )]._position = _killer._position;
    }

    void AsymmetricHorrorMatch::leaveActivity( int32 survivorIndex )
    {
        AsymmetricHorrorSurvivor&  survivor  = _listSurvivor[static_cast<size_t>( survivorIndex )];
        InteractionProgress* const pProgress = findActivityProgressMutable( survivorIndex );
        if ( pProgress != nullptr )
            (void)pProgress->leave( static_cast<uint32>( survivorIndex ) );
        const SurvivorActivityOps::Row& row = SurvivorActivityOps::getRow( survivor._activity );
        if ( row._onLeave != nullptr )
            row._onLeave( *this, survivorIndex, survivor._activityTarget );
        survivor.clearActivity();
    }

    void AsymmetricHorrorMatch::dropCarried( bool bStunKiller, Duration stunTime )
    {
        const int32 survivorIndex = _killer._carrying;
        if ( VectorUtil::isValidIndex( _listSurvivor, survivorIndex ) == false )
            return;
        _killer._carrying                  = constant::InvalidIndex::kInt32;
        AsymmetricHorrorSurvivor& survivor = _listSurvivor[static_cast<size_t>( survivorIndex )];
        restoreInjured( survivor );
        survivor._position = _killer._position;
        if ( bStunKiller )
            stunKiller( stunTime );
    }

    void AsymmetricHorrorMatch::stunKiller( Duration stun )
    {
        _killer._stunRemaining.extendTo( stun );
        _killer._busyRemaining.clear();
        _killer._breakingPallet = constant::InvalidIndex::kInt32;
        if ( _killer._bVaulting == SW_TRUE )
        {
            _killer._position  = _killer._busyExit;
            _killer._bVaulting = SW_FALSE;
        }
        pushEvent( AsymmetricHorrorEvent::Type::KillerStunned, nullopt, nullopt, stun.toSecondsFloat32(), _killer._position );
    }

    void AsymmetricHorrorMatch::startCollapse()
    {
        if ( _bCollapseStarted == SW_TRUE )
            return;
        _bCollapseStarted = SW_TRUE;
        _collapseRemaining.start( _pCatalog->getRules()._endgame._collapseTime );
        pushEvent( AsymmetricHorrorEvent::Type::CollapseStarted, nullopt, nullopt, _collapseRemaining.getRemaining(), float3{} );
    }

    void AsymmetricHorrorMatch::resolveEnd()
    {
        if ( _bEndReported == SW_TRUE || countStandingSurvivors() > 0 )
            return;
        const int32 sacrificed = VectorUtil::countBy<&AsymmetricHorrorSurvivor::_state>( _listSurvivor, SurvivorState::Sacrificed );
        const int32 escaped    = VectorUtil::countBy<&AsymmetricHorrorSurvivor::_state>( _listSurvivor, SurvivorState::Escaped );
        // 희생이 많으면 살인마, 탈출이 많으면 생존자가 이기고, 같으면 무승부이다.
        optional<int32> winner;
        if ( sacrificed > escaped )
            winner = _killerTeam;
        else if ( escaped > sacrificed )
            winner = _survivorTeam;
        _bEndReported = SW_TRUE;
        _match.finishMatch( winner );
    }

    void AsymmetricHorrorMatch::awardScore( StatBlock& outScore, AsymmetricHorrorScoreAction action, float32 amount )
    {
        const AsymmetricHorrorScoreRule* pRule = _pCatalog->findScoreRule( action );
        if ( pRule == nullptr )
            return;
        const float32 cap   = _pCatalog->getCategoryCap( pRule->_category );
        float32       value = outScore.getValue( pRule->_category ) + pRule->_points * amount;
        if ( cap > 0.0f )
            value = MathUtil::min( value, cap );
        outScore.setValue( pRule->_category, value );
    }

    bool AsymmetricHorrorMatch::configureGenerator( int32 generator, bool bRegressing )
    {
        const AsymmetricHorrorRules& rules = _pCatalog->getRules();
        InteractionRules             config;
        config._duration             = rules._generator._time;
        config._listParticipantScale = rules._generator._listScale;
        config._gradeBonus           = rules._skillCheck._bonus;
        config._regressionRate       = bRegressing ? rules._generator._kickRegression : 0.0f;
        config._skillCheckInterval   = rules._generator._skillCheckInterval;
        config._skillCheckLeadTime   = rules._skillCheck._leadTime;
        config._skillCheckPenalty    = rules._skillCheck._failPenalty;
        config._maxParticipants      = rules._generator._maxRepairers;

        // 다시 설정해도 진행량은 남긴다(걷어차기 퇴행을 켜고 끄는 데 쓴다).
        GeneratorState& target   = _listGenerator[static_cast<size_t>( generator )];
        const float32   progress = target._progress.getProgress();
        if ( target._progress.initialize( config, &_pCatalog->getJudge(),
                                          DeterministicRandom32::deriveSeed( _settings._seed, ( static_cast<uint32>( generator + 1 ) * AsymmetricHorrorMatchInternal::kGeneratorSeedMix ) ^ _tick ) ) == false )
            return false;
        target._progress.setProgress( progress );
        _listInteractionScratch.clear();
        target._progress.pollEvents( _listInteractionScratch );
        target._bKicked = bRegressing ? SW_TRUE : SW_FALSE;
        return true;
    }

    void AsymmetricHorrorMatch::makeNoise( int32 survivor, float32 radius, const float3& position )
    {
        if ( VectorUtil::isValidIndex( _listSurvivor, survivor ) )
        {
            AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
            target._noiseRadius              = MathUtil::max( target._noiseRadius, radius );
            target._noiseRemaining.start( Duration::fromSeconds( _settings._fixedStep * 2.0f ) );
        }
        pushEvent( AsymmetricHorrorEvent::Type::Noise, survivor, nullopt, radius, position );
    }

    void AsymmetricHorrorMatch::makeSnapshot( AsymmetricHorrorSnapshot& outSnapshot ) const
    {
        outSnapshot                          = AsymmetricHorrorSnapshot{};
        outSnapshot._tick                    = _tick;
        outSnapshot._phase                   = _match.getPhase();
        outSnapshot._killerPosition          = _killer._position;
        outSnapshot._killerStun              = _killer._stunRemaining.getRemaining();
        outSnapshot._killerCooldownRemaining = _killer._attackCooldown.getRemaining();
        outSnapshot._killerCarrying          = _killer._carrying;
        outSnapshot._collapseRemaining       = _collapseRemaining.getRemaining();
        outSnapshot._bGatesPowered           = _bGatesPowered;
        outSnapshot._bHatchOpen              = _bHatchOpen;
        outSnapshot._bCollapseStarted        = _bCollapseStarted;
        for ( const AsymmetricHorrorSurvivor& survivor : _listSurvivor )
        {
            AsymmetricHorrorSurvivorSnapshot entry;
            entry._position       = survivor._position;
            entry._hookRemaining  = survivor._hookStageRemaining.getRemaining();
            entry._healProgress   = survivor._healing.getProgress();
            entry._bleedout       = survivor._healthStateMachine.isDowned() ? survivor._healthStateMachine.getDownedHealth() : 0.0f;
            entry._wiggleProgress = survivor._wiggleProgress;
            entry._hookStage      = survivor._hookStage;
            entry._state          = survivor._state;
            entry._activity       = survivor._activity;
            outSnapshot._listSurvivor.push_back( entry );
        }
        for ( const GeneratorState& generator : _listGenerator )
        {
            uint8 flag = 0;
            flag |= generator._progress.isCompleted() ? 1u : 0u;
            flag |= generator._bKicked == SW_TRUE ? 2u : 0u;
            flag |= generator._bBlocked == SW_TRUE ? 4u : 0u;
            AsymmetricHorrorGeneratorSnapshot entry;
            entry._progress = generator._progress.getProgress();
            entry._flag     = flag;
            outSnapshot._listGenerator.push_back( entry );
        }
        for ( const Gate& gate : _listGate )
        {
            outSnapshot._listGateProgress.push_back( gate._progress.getProgress() );
        }
        for ( const Pallet& pallet : _listPallet )
        {
            outSnapshot._listPalletState.push_back( pallet._state );
        }
        for ( const Window& window : _listWindow )
        {
            outSnapshot._listWindowBlocked.push_back( window._blockedRemaining.isActive() ? SW_TRUE : SW_FALSE );
        }
    }

    void AsymmetricHorrorMatch::serializeState( StateIO& io )
    {
        io.expect( _settings._killerID );
        if ( io.isOk() == false )
            return;
        // 같은 설정과 카탈로그로 새 판을 열고, 무대와 생존자를 add... 로 다시 만든 뒤(규칙에서 오는 설정) 상태를 덮는다.
        if ( io.isReading() )
        {
            optional<AsymmetricHorrorMatch> restored = make( _settings, *_pCatalog );
            if ( io.validate( restored.has_value() ) == false )
                return;
            *this = std::move( *restored );
        }
        // 리플렉션 상태 칸(해치 자리 · 완료 수 · 팀 · 걸음 수 · 깃발 · 걸음 시계 · 붕괴 남은 시간 · 살인마)은 새 판으로 덮은 뒤에 읽는다. 앞에 읽으면 덮기가 지운다.
        io.reflected( *this );
        uint8 bStarted = _bStarted; // 시작한 판이면 `addSurvivor` 가 거절하므로 생존자를 다시 세운 끝에 옮긴다
        io.flag( bStarted );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _match.initialize( bStarted == SW_TRUE ? makeMatchRules() : MatchRules{}, StepSeconds{ _settings._fixedStep } );
        io.value( _match );
        if ( io.isOk() == false )
            return;

        // 무대: 위치를 먼저 싣고(읽는 쪽이 add... 로 다시 만든다) 그 위에 상태를 덮는다.
        uint32 palletCount = 0;
        serializeStage( io, palletCount );
        if ( io.isOk() == false )
            return;

        uint32 survivorCount = static_cast<uint32>( _listSurvivor.size() );
        // 생존자마다 최소한 위치(12) + 실수, 타이머, 정수 필드(60) + 체력, 치료, 점수
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinSurvivorStateBytes, survivorCount );
        for ( uint32 index = 0; index < survivorCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listSurvivor[index]._position : float3{};
            io.value( position );
            if ( io.isOk() == false )
                return;
            int32 survivor = static_cast<int32>( index );
            if ( io.isReading() )
            {
                const expected<int32> added = addSurvivor( position );
                if ( io.validate( added.has_value() ) == false )
                    return;
                survivor = *added;
            }
            serializeSurvivor( io, _listSurvivor[static_cast<size_t>( survivor )] );
        }
        // 살인마는 리플렉션 칸으로 실렸다. 든 생존자 · 부수는 판자 번호는 무대 · 생존자를 다시 세운 지금에야 범위를 안다.
        io.validate( constant::InvalidIndex::kInt32 <= _killer._carrying && _killer._carrying < static_cast<int32>( survivorCount ) &&
                     constant::InvalidIndex::kInt32 <= _killer._breakingPallet && _killer._breakingPallet < static_cast<int32>( palletCount ) );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _bStarted = bStarted;
        io.validate( isStateConsistent() );
        _eventBuffer.clear();
    }

    bool AsymmetricHorrorMatch::isStateConsistent() const
    {
        const AsymmetricHorrorRules& rules = _pCatalog->getRules();
        // 판. 시작 전이면 번호가 없고, 시작했으면 팀과 참가자가 맞으며, 결과를 알린 것과 판이 끝난 것이 같다.
        const bool              bStarted        = _bStarted == SW_TRUE;
        const MatchParticipant* pKillerEntry    = _match.findParticipant( _killer._participant );
        const bool              bMatchInvalid   = bStarted ? ( _match.findTeam( _survivorTeam ) == nullptr || _match.findTeam( _killerTeam ) == nullptr || _survivorTeam == _killerTeam || pKillerEntry == nullptr || pKillerEntry->_team != _killerTeam ||
                                                               ( _bEndReported == SW_TRUE ) != isMatchEnded() )
                                                           : ( _survivorTeam != constant::InvalidIndex::kInt32 || _killerTeam != constant::InvalidIndex::kInt32 || _killer._participant != constant::InvalidIndex::kInt32 || _bEndReported == SW_TRUE );
        const bool              bEndgameInvalid = ( _bHatchOpen == SW_TRUE && ( _bHatchPlaced == SW_FALSE || _bHatchClosed == SW_TRUE ) ) || ( _bCollapseStarted == SW_FALSE && _collapseRemaining.isActive() );
        if ( bMatchInvalid || bEndgameInvalid )
            return false;

        // 발전기. 완료 수는 끝난 발전기의 수이고, 그만큼 고쳤으면 전원이 들어와 있고, 막힘은 전원 뒤에 끝나지 않은 발전기에만 있다.
        int32 completedCount = 0;
        for ( const GeneratorState& generator : _listGenerator )
        {
            const bool bCompleted = generator._progress.isCompleted();
            completedCount += bCompleted ? 1 : 0;
            const bool bBlockInvalid = _bGatesPowered == SW_FALSE || bCompleted;
            if ( generator._bBlocked == SW_TRUE && bBlockInvalid )
                return false;
        }
        const bool bPowerMissing = completedCount >= rules._generatorsRequired && _bGatesPowered == SW_FALSE;
        if ( completedCount != _completedGeneratorCount || bPowerMissing )
            return false;

        for ( const Window& window : _listWindow )
        {
            const bool bVaultCountValid = 0 <= window._chaseVaultCount && window._chaseVaultCount < rules._window._blockCount;
            if ( window._blockedRemaining._remaining < 0.0f || bVaultCountValid == false )
                return false;
        }
        const Pallet* const pBreaking        = VectorUtil::findAt( _listPallet, _killer._breakingPallet );
        const bool          bBreakingInvalid = _killer._breakingPallet >= 0 && ( pBreaking == nullptr || pBreaking->_state != PalletState::Dropped );
        if ( bBreakingInvalid )
            return false;

        // 생존자마다 상태 · 체력 · 갈고리 · 하던 일. 진행의 참가자는 그 일을 하는 사람이고, 들린 사람은 살인마가 든 사람이다.
        for ( int32 index = 0; index < getSurvivorCount(); ++index )
        {
            const AsymmetricHorrorSurvivor& survivor         = _listSurvivor[static_cast<size_t>( index )];
            const bool                      bBodyValid       = SurvivorStateOps::getRow( survivor._state )._isBodyValid( survivor, rules );
            const MatchParticipant*         pEntry           = _match.findParticipant( survivor._participant );
            const bool                      bEntryInvalid    = bStarted ? ( pEntry == nullptr || pEntry->_team != _survivorTeam ) : survivor._participant != constant::InvalidIndex::kInt32;
            const bool                      bCarryInvalid    = ( survivor._state == SurvivorState::Carried ) != ( _killer._carrying == index );
            const bool                      bSurvivorInvalid = bBodyValid == false || bEntryInvalid || bCarryInvalid || survivor._hookStage > rules._hook._stages;
            if ( bSurvivorInvalid )
                return false;

            // 하던 일은 움직일 수 있는 상태에서만 있다. 맞거나 들리면 `leaveActivity` 가 뗀다.
            const bool bActivityAllowed = survivor._activity == SurvivorActivity::None || survivor.isOnFeet();
            if ( bActivityAllowed == false || SurvivorActivityOps::getRow( survivor._activity )._isTargetValid( *this, index, survivor._activityTarget ) == false )
                return false;
        }

        // 거꾸로도 본다. 끝난 진행에는 떠나지 않은 참가자가 남아 있고, 그 밖의 참가자는 그 진행을 하는 생존자뿐이다.
        const auto isParticipantCountValid = [this]( const InteractionProgress& progress )
        {
            int32 workerCount = 0;
            for ( int32 index = 0; index < getSurvivorCount(); ++index )
            {
                workerCount += findActivityProgress( index ) == &progress ? 1 : 0;
            }
            return progress.getParticipantCount() == workerCount;
        };
        for ( const GeneratorState& generator : _listGenerator )
        {
            if ( generator._progress.isCompleted() == false && isParticipantCountValid( generator._progress ) == false )
                return false;
        }
        for ( const Gate& gate : _listGate )
        {
            if ( gate._progress.isCompleted() == false && isParticipantCountValid( gate._progress ) == false )
                return false;
        }
        for ( const AsymmetricHorrorSurvivor& survivor : _listSurvivor )
        {
            if ( isParticipantCountValid( survivor._healing ) == false )
                return false;
        }
        for ( size_t index = 0; index < _listLocker.size(); ++index )
        {
            const int32 occupant = _listLocker[index]._occupant;
            if ( occupant == constant::InvalidIndex::kInt32 )
                continue;
            const bool bInvalid = VectorUtil::isValidIndex( _listSurvivor, occupant ) == false || _listSurvivor[static_cast<size_t>( occupant )].isHidden() == false || _listSurvivor[static_cast<size_t>( occupant )]._activityTarget != static_cast<int32>( index );
            if ( bInvalid )
                return false;
        }
        return true;
    }

    MatchRules AsymmetricHorrorMatch::makeMatchRules() const
    {
        MatchRules settings;
        settings._bRespawn = SW_FALSE;
        return settings;
    }

    void AsymmetricHorrorMatch::serializeSurvivor( StateIO& io, AsymmetricHorrorSurvivor& survivor ) const
    {
        io.value( survivor._healthStateMachine );
        io.value( survivor._healing );
        io.value( survivor._score );
        io.value( survivor._lastMoveSpeed );
        io.value( survivor._hasteRemaining );
        io.value( survivor._hookStageRemaining );
        io.value( survivor._struggleIdle );
        io.value( survivor._wiggleProgress );
        io.value( survivor._vaultRemaining );
        io.value( survivor._noiseRadius );
        io.value( survivor._noiseRemaining );
        io.value( survivor._vaultExit );
        io.value( survivor._hookStage );
        io.value( survivor._activityTarget );
        io.value( survivor._participant );
        io.enumValue( survivor._state );
        io.enumValue( survivor._activity );
        io.flag( survivor._bStruggling );
        io.flag( survivor._bWiggling );
        io.flag( survivor._bBledOut );
        io.validate( 0.0f <= survivor._lastMoveSpeed && 0.0f <= survivor._struggleIdle && 0.0f <= survivor._wiggleProgress && survivor._wiggleProgress < 1.0f && 0.0f <= survivor._noiseRadius && 0 <= survivor._hookStage );
    }

    void AsymmetricHorrorMatch::serializeStage( StateIO& io, uint32& inoutPalletCount )
    {
        uint32 hookCount = static_cast<uint32>( _listHook.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinHookStateBytes, hookCount );
        for ( uint32 index = 0; index < hookCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listHook[index] : float3{};
            io.value( position );
            if ( io.isReading() )
                (void)addHook( position );
        }
        inoutPalletCount = static_cast<uint32>( _listPallet.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinPalletStateBytes, inoutPalletCount );
        for ( uint32 index = 0; index < inoutPalletCount && io.isOk(); ++index )
        {
            float3      position = io.isWriting() ? _listPallet[index]._position : float3{};
            PalletState state    = io.isWriting() ? _listPallet[index]._state : PalletState{};
            io.value( position );
            io.enumValue( state );
            if ( io.isOk() == false )
                return;
            if ( io.isReading() )
                _listPallet[static_cast<size_t>( addPallet( position ) )]._state = state;
        }
        uint32 lockerCount = static_cast<uint32>( _listLocker.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinLockerStateBytes, lockerCount );
        for ( uint32 index = 0; index < lockerCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listLocker[index]._position : float3{};
            int32  occupant = io.isWriting() ? _listLocker[index]._occupant : constant::InvalidIndex::kInt32;
            io.value( position );
            io.value( occupant );
            if ( io.isReading() )
                _listLocker[static_cast<size_t>( addLocker( position ) )]._occupant = occupant;
        }
        uint32 windowCount = static_cast<uint32>( _listWindow.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinWindowStateBytes, windowCount );
        for ( uint32 index = 0; index < windowCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listWindow[index]._position : float3{};
            io.value( position );
            Window& window = _listWindow[io.isWriting() ? static_cast<size_t>( index ) : static_cast<size_t>( addWindow( position ) )];
            io.value( window._blockedRemaining );
            io.value( window._chaseVaultCount );
        }
        uint32 generatorCount = static_cast<uint32>( _listGenerator.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinGeneratorStateBytes, generatorCount );
        for ( uint32 index = 0; index < generatorCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listGenerator[index]._position : float3{};
            uint8  bKicked  = io.isWriting() ? _listGenerator[index]._bKicked : SW_FALSE;
            uint8  bBlocked = io.isWriting() ? _listGenerator[index]._bBlocked : SW_FALSE;
            io.value( position );
            io.flag( bKicked );
            io.flag( bBlocked );
            if ( io.isOk() == false )
                return;
            int32 generator = static_cast<int32>( index );
            if ( io.isReading() )
            {
                const expected<int32> added = addGenerator( position );
                if ( io.validate( added.has_value() && configureGenerator( *added, bKicked == SW_TRUE ) ) == false ) // 걷어차인 발전기는 퇴행 규칙을 쓴다
                    return;
                generator                                                  = *added;
                _listGenerator[static_cast<size_t>( generator )]._bBlocked = bBlocked;
            }
            io.value( _listGenerator[static_cast<size_t>( generator )]._progress );
        }
        uint32 gateCount = static_cast<uint32>( _listGate.size() );
        io.serializeCount( AsymmetricHorrorMatchInternal::kMinGateStateBytes, gateCount );
        for ( uint32 index = 0; index < gateCount && io.isOk(); ++index )
        {
            float3 position = io.isWriting() ? _listGate[index]._position : float3{};
            io.value( position );
            if ( io.isOk() == false )
                return;
            int32 gate = static_cast<int32>( index );
            if ( io.isReading() )
            {
                const expected<int32> added = addGate( position );
                if ( io.validate( added.has_value() ) == false )
                    return;
                gate = *added;
            }
            io.value( _listGate[static_cast<size_t>( gate )]._progress );
        }
    }

    void AsymmetricHorrorMatch::step( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        ++_tick;
        if ( isMatchEnded() == false )
        {
            stepKiller( step );
            for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
            {
                stepSurvivor( survivor, step );
            }
            stepGenerators( step );
            stepGates( step );
            stepWindows( deltaTime );
            stepEndgame( step );
            resolveEnd();
        }
        _match.update();
    }

    void AsymmetricHorrorMatch::stepKiller( StepSeconds step )
    {
        _killer._attackCooldown.update( step );
        _killer._abilityCooldown.update( step );
        _killer._abilityRemaining.update( step );
        _killer._stunRemaining.update( step );
        if ( _killer._busyRemaining.isActive() == false )
            return;
        if ( _killer._busyRemaining.update( step ) == false )
            return;
        if ( _killer._breakingPallet >= 0 )
        {
            const int32 pallet      = _killer._breakingPallet;
            Pallet&     broken      = _listPallet[static_cast<size_t>( pallet )]; // 부수기 시작에서 번호를 보았고, 복원은 isStateConsistent 가 본다
            broken._state           = PalletState::Broken;
            _killer._breakingPallet = constant::InvalidIndex::kInt32;
            awardScore( _killer._score, AsymmetricHorrorScoreAction::BreakPallet, 1.0f );
            pushEvent( AsymmetricHorrorEvent::Type::PalletBroken, nullopt, pallet, 0.0f, broken._position );
        }
        if ( _killer._bVaulting == SW_TRUE )
        {
            _killer._position  = _killer._busyExit;
            _killer._bVaulting = SW_FALSE;
            syncCarriedPosition();
        }
    }

    void AsymmetricHorrorMatch::stepSurvivor( int32 survivorIndex, StepSeconds step )
    {
        AsymmetricHorrorSurvivor& survivor = _listSurvivor[static_cast<size_t>( survivorIndex )];
        survivor._hasteRemaining.update( step );
        survivor._noiseRemaining.update( step );
        if ( survivor._noiseRemaining.isActive() == false )
            survivor._noiseRadius = 0.0f;

        if ( survivor._activity == SurvivorActivity::Vaulting )
        {
            survivor._vaultRemaining.update( step );
            if ( survivor._vaultRemaining.isActive() == false )
            {
                survivor._position = survivor._vaultExit;
                survivor.clearActivity();
                releaseFarHealers( survivorIndex );
            }
        }

        if ( SurvivorStateOps::getRow( survivor._state )._step( *this, survivorIndex, step ) == false )
            return;

        // 이 생존자를 치료하는 진행이며, 치료하는 쪽들이 붙어 있다.
        if ( survivor._healing.getParticipantCount() > 0 )
        {
            survivor._healing.update( step );
            settleHealing( survivorIndex );
        }
        survivor._lastMoveSpeed = 0.0f; // 이동은 걸음 사이에 들어오므로, 다음 걸음까지만 빠른 넘기 판정에 쓴다
    }

    void AsymmetricHorrorMatch::settleHealing( int32 patient )
    {
        AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( patient )];
        if ( drainProgress( target._healing, target._position ) )
            finishHeal( patient );
    }

    void AsymmetricHorrorMatch::stepGenerators( StepSeconds step )
    {
        for ( int32 index = 0; index < static_cast<int32>( _listGenerator.size() ); ++index )
        {
            GeneratorState& generator = _listGenerator[static_cast<size_t>( index )];
            if ( generator._progress.isCompleted() || generator._bBlocked == SW_TRUE )
                continue;
            const float32 before = generator._progress.getProgress();
            generator._progress.update( step );
            const float32 gained = generator._progress.getProgress() - before;
            if ( gained > 0.0f )
            {
                const int32 participantCount = generator._progress.getParticipantCount();
                for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
                {
                    AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
                    if ( target._activity == SurvivorActivity::Repairing && target._activityTarget == index )
                        awardScore( target._score, AsymmetricHorrorScoreAction::Repair, gained / static_cast<float32>( MathUtil::max( 1, participantCount ) ) );
                }
            }
            // 다 줄면 퇴행 규칙도 내린다. 표시만 내리면 다음에 고치다 손을 뗄 때 걷어차지 않아도 줄었다.
            if ( generator._bKicked == SW_TRUE && generator._progress.getProgress() <= 0.0f )
                (void)configureGenerator( index, false ); // 같은 규칙을 `addGenerator` 가 이미 받았다
            settleGenerator( index );
        }
    }

    void AsymmetricHorrorMatch::settleGenerator( int32 generatorIndex )
    {
        GeneratorState& generator = _listGenerator[static_cast<size_t>( generatorIndex )];
        if ( drainProgress( generator._progress, generator._position ) == false )
            return;

        // 다 고쳤다. 고치던 사람은 손을 뗀다.
        for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
        {
            AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
            if ( target._activity == SurvivorActivity::Repairing && target._activityTarget == generatorIndex )
                target.clearActivity();
        }
        generator._bKicked = SW_FALSE;
        ++_completedGeneratorCount;
        pushEvent( AsymmetricHorrorEvent::Type::GeneratorCompleted, nullopt, generatorIndex, static_cast<float32>( _completedGeneratorCount ), generator._position );
        if ( _completedGeneratorCount < _pCatalog->getRules()._generatorsRequired || _bGatesPowered == SW_TRUE )
            return;
        _bGatesPowered = SW_TRUE;
        for ( int32 other = 0; other < static_cast<int32>( _listGenerator.size() ); ++other )
        {
            GeneratorState& rest = _listGenerator[static_cast<size_t>( other )];
            if ( rest._progress.isCompleted() == false )
                rest._bBlocked = SW_TRUE;
        }
        for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
        {
            if ( _listSurvivor[static_cast<size_t>( survivor )]._activity == SurvivorActivity::Repairing )
                leaveActivity( survivor );
        }
        pushEvent( AsymmetricHorrorEvent::Type::GatesPowered, nullopt, nullopt, 0.0f, generator._position );
    }

    void AsymmetricHorrorMatch::stepGates( StepSeconds step )
    {
        for ( int32 index = 0; index < static_cast<int32>( _listGate.size() ); ++index )
        {
            Gate& gate = _listGate[static_cast<size_t>( index )];
            if ( gate._progress.isCompleted() || gate._progress.getParticipantCount() == 0 )
                continue;
            gate._progress.update( step );
            if ( drainProgress( gate._progress, gate._position ) == false )
                continue;
            for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
            {
                AsymmetricHorrorSurvivor& target = _listSurvivor[static_cast<size_t>( survivor )];
                if ( target._activity == SurvivorActivity::OpeningGate && target._activityTarget == index )
                    target.clearActivity();
            }
            pushEvent( AsymmetricHorrorEvent::Type::GateOpened, nullopt, index, 0.0f, gate._position );
            startCollapse();
        }
    }

    void AsymmetricHorrorMatch::stepWindows( float32 deltaTime )
    {
        for ( Window& window : _listWindow )
        {
            // 풀린 걸음의 늦음은 쓰는 곳이 없어 바로 지운다 — 상태의 남은 시간은 늘 0 이상이고, 읽기는 음수를 거절한다
            if ( window._blockedRemaining.update( GameSeconds{ deltaTime } ) )
                window._blockedRemaining.clear();
        }
    }

    void AsymmetricHorrorMatch::stepEndgame( StepSeconds step )
    {
        const AsymmetricHorrorRules& rules            = _pCatalog->getRules();
        const int32                  standing         = countStandingSurvivors();
        const bool                   bShouldOpenHatch = _bHatchPlaced == SW_TRUE && _bHatchOpen == SW_FALSE && _bHatchClosed == SW_FALSE && 0 < standing && standing <= rules._endgame._hatchRemaining;
        if ( bShouldOpenHatch )
        {
            _bHatchOpen = SW_TRUE;
            pushEvent( AsymmetricHorrorEvent::Type::HatchOpened, nullopt, nullopt, 0.0f, _hatchPosition );
        }
        if ( _bCollapseStarted == SW_FALSE || _collapseRemaining.isActive() == false )
            return;
        bool bSlowed = false;
        for ( const AsymmetricHorrorSurvivor& survivor : _listSurvivor )
        {
            bSlowed = bSlowed || survivor.isHelpless();
        }
        _collapseRemaining.update( step * ( bSlowed ? rules._endgame._slowScale : 1.0f ) );
        if ( _collapseRemaining.isActive() )
            return;
        // 붕괴가 끝났다. 아직 남은 생존자는 모두 희생된다.
        for ( int32 survivor = 0; survivor < getSurvivorCount(); ++survivor )
        {
            if ( _listSurvivor[static_cast<size_t>( survivor )].isStanding() )
                sacrifice( survivor, false );
        }
    }

    bool AsymmetricHorrorMatch::drainProgress( InteractionProgress& progress, const float3& position )
    {
        _listInteractionScratch.clear();
        progress.pollEvents( _listInteractionScratch );
        bool bCompleted = false;
        for ( const InteractionEvent& event : _listInteractionScratch )
        {
            const int32 subject = static_cast<int32>( event._participantID );
            switch ( event._type )
            {
                case InteractionEvent::Type::SkillCheckStarted:
                {
                    pushEvent( AsymmetricHorrorEvent::Type::SkillCheckStarted, subject, nullopt, event._value, position );
                    break;
                }
                case InteractionEvent::Type::SkillCheckSucceeded:
                {
                    pushEvent( AsymmetricHorrorEvent::Type::SkillCheckResult, subject, nullopt, 1.0f, position );
                    if ( VectorUtil::isValidIndex( _listSurvivor, subject ) )
                        awardScore( _listSurvivor[static_cast<size_t>( subject )]._score, AsymmetricHorrorScoreAction::SkillCheck, 1.0f );
                    break;
                }
                case InteractionEvent::Type::SkillCheckFailed:
                {
                    pushEvent( AsymmetricHorrorEvent::Type::SkillCheckResult, subject, nullopt, 0.0f, position );
                    if ( event._bNoise == SW_TRUE )
                        makeNoise( subject, _pCatalog->getRules()._generator._noiseRadius, position );
                    break;
                }
                case InteractionEvent::Type::Completed:
                {
                    bCompleted = true;
                    break;
                }
                default: // 매치가 알리지 않는 상호작용
                {
                    break;
                }
            }
        }
        return bCompleted;
    }
} // namespace sw
