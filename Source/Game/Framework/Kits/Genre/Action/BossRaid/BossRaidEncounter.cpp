#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidEncounter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/SeatMaskUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

namespace sw
{
    namespace
    {
        struct BossRaidEncounterInternal
        {
            static constexpr float32  kZoneCosine        = 0.7071f; ///< 앞 · 뒤 90 도
            static constexpr float32  kArriveDistance    = 0.3f;
            static constexpr float32  kBossReach         = 4.0f; ///< 대상이 이보다 멀면 보스가 다가간다
            static constexpr float32  kBossRoam          = 4.0f; ///< 보스가 가운데에서 벗어나는 한계
            static constexpr float32  kItemRange         = 6.0f;
            static constexpr Duration kReviveDelay       = Duration::fromSeconds( 3 );
            static constexpr float32  kEnragedHasteScale = 0.5f;
            static constexpr float32  kMinCooldownScale  = 0.1f;
            static constexpr float32  kLineTolerance     = 0.01f;
            static constexpr float32  kPotionRatio       = 0.4f;
            static constexpr float32  kAllySpacing       = 0.8f;
            static constexpr float32  kCounterStand      = 2.5f;
            static constexpr float32  kDodgeMargin       = 1.0f;
            static constexpr float32  kStartDistance     = 6.0f;
            static constexpr float32  kStartSpacing      = 2.0f;
            static constexpr float32  kPartyCenter       = 1.5f; ///< 공격대 번호의 가운데(좌우로 벌려 세운다)
            static constexpr float2   kStartFacing{ 0.0f, -1.0f };

            static float2 clampToRadius( const float2& point, float32 radius ) { return point.clampedToLength( radius ); }
        };
    } // namespace

    struct BossRaidEncounter::GimmickOps
    {
        struct Row
        {
            void ( *_start )( BossRaidEncounter& self );
            /** @brief 봇의 이동 목표입니다. 기믹이 자리를 정하지 않으면 @p goal 그대로입니다. */
            float2 ( *_chooseGoal )( const BossRaidEncounter& self, const BossRaidMember& member, bool bLeader, const float2& goal );
            /** @brief 시간이 다 되기 전의 판정입니다. 아직 모르면 비었습니다. */
            optional<bool> ( *_computeEarlyResult )( BossRaidEncounter& self );
            /** @brief 제한 시간이 끝났을 때 통과했는지입니다. */
            bool ( *_isPassedAtTimeout )( const BossRaidEncounter& self, const BossRaidMechanicDef& gimmick );
        };

        static void startPosition( BossRaidEncounter& self ) { self._safeSpot = computePillarPosition( self._random.nextInt( 0, kPillarCount - 1 ) ); }
        static void startColor( BossRaidEncounter& self )
        {
            for ( BossRaidMember& member : self._members )
            {
                member._color = self._random.nextInt( 0, kColorCount - 1 );
            }
        }
        static void startOrder( BossRaidEncounter& self )
        {
            vector<int32> pillars{ 0, 1, 2, 3 };
            for ( int32 step = 0; step < kOrderLength; ++step )
            {
                const int32 pick = self._random.nextInt( 0, static_cast<int32>( pillars.size() ) - 1 );
                self._orders.push_back( pillars[static_cast<size_t>( pick )] );
                pillars.erase( pillars.begin() + pick );
            }
            // 열릴 때 밟고 있던 기둥은 밟은 것으로 치지 않는다(첫 차례 기둥이면 바로 인정한다)
            const int32 current = self.findPillar( self._members.front()._position );
            self._lastPillar    = current == self._orders.front() ? kNoIndex : current;
        }
        static void startNothing( BossRaidEncounter& ) {}

        static float2 chooseSafeSpot( const BossRaidEncounter& self, const BossRaidMember&, bool, const float2& ) { return self._safeSpot; }
        static float2 chooseColorPillar( const BossRaidEncounter&, const BossRaidMember& member, bool, const float2& ) { return computePillarPosition( member._color ); }
        static float2 chooseNextPillar( const BossRaidEncounter& self, const BossRaidMember& member, bool bLeader, const float2& )
        {
            const bool bStep = bLeader && self._orderStep < static_cast<int32>( self._orders.size() );
            return bStep ? computePillarPosition( self._orders[static_cast<size_t>( self._orderStep )] ) : member._position;
        }
        static float2 keepGoal( const BossRaidEncounter&, const BossRaidMember&, bool, const float2& goal ) { return goal; }

        static optional<bool> computeNoResult( BossRaidEncounter& ) { return nullopt; }
        static optional<bool> computeOrderResult( BossRaidEncounter& self )
        {
            if ( self._members.front()._health.isAlive() == false )
                return nullopt;
            const int32 pillar  = self.findPillar( self._members.front()._position );
            const bool  bStepOn = pillar != self._lastPillar && pillar >= 0;
            self._lastPillar    = pillar;
            if ( bStepOn == false )
                return nullopt;
            if ( pillar != self._orders[static_cast<size_t>( self._orderStep )] )
                return false;
            ++self._orderStep;
            if ( self._orderStep == static_cast<int32>( self._orders.size() ) )
                return true;
            return nullopt;
        }
        static optional<bool> computePoiseResult( BossRaidEncounter& self )
        {
            if ( self._bossHealth.isPoiseBroken() )
                return true;
            return nullopt;
        }

        /** @brief 살아 있는 대원이 모두 @p computeSpot 이 정한 제 자리 안에 있으면 true 입니다. */
        template <typename TFunction>
        static bool isEveryoneOnSpot( const BossRaidEncounter& self, const BossRaidMechanicDef& gimmick, TFunction&& computeSpot )
        {
            bool bPassed = true;
            for ( const BossRaidMember& member : self._members )
            {
                if ( member._health.isAlive() )
                    bPassed = bPassed && float2::getDistance( member._position, computeSpot( member ) ) <= gimmick._radius;
            }
            return bPassed;
        }
        static bool isEveryoneSafe( const BossRaidEncounter& self, const BossRaidMechanicDef& gimmick )
        {
            return isEveryoneOnSpot( self, gimmick, [&self]( const BossRaidMember& )
            { return self._safeSpot; } );
        }
        static bool isEveryoneOnColor( const BossRaidEncounter& self, const BossRaidMechanicDef& gimmick )
        {
            return isEveryoneOnSpot( self, gimmick, []( const BossRaidMember& member )
            { return computePillarPosition( member._color ); } );
        }
        static bool isNeverPassed( const BossRaidEncounter&, const BossRaidMechanicDef& ) { return false; }

        static const Row& find( BossRaidMechanicType type )
        {
            static constexpr EnumArray<BossRaidMechanicType, Row> kRows = EnumArray<BossRaidMechanicType, Row>::makeKeyed( {
                {BossRaidMechanicType::Position,    { &startPosition, &chooseSafeSpot, &computeNoResult, &isEveryoneSafe }},
                {   BossRaidMechanicType::Order,   { &startOrder, &chooseNextPillar, &computeOrderResult, &isNeverPassed }},
                {   BossRaidMechanicType::Color, { &startColor, &chooseColorPillar, &computeNoResult, &isEveryoneOnColor }},
                { BossRaidMechanicType::Stagger,         { &startNothing, &keepGoal, &computePoiseResult, &isNeverPassed }},
            } );
            return kRows[type];
        }
    };

    float2 BossRaidEncounter::computePillarPosition( int32 index )
    {
        const float2 positions[kPillarCount] = {
            float2{        0.0f,  kPillarRing},
            float2{ kPillarRing,         0.0f},
            float2{        0.0f, -kPillarRing},
            float2{-kPillarRing,         0.0f},
        };
        return positions[static_cast<size_t>( MathUtil::clamp( index, 0, kPillarCount - 1 ) )];
    }

    bool BossRaidEncounter::start( const BossRaidCatalog& catalog, const SkillTreeCatalog& trees, const BossRaidBuild& build, int32 gateIndex, uint32 seed )
    {
        using Internal = BossRaidEncounterInternal;

        const bool bGateValid = 0 <= gateIndex && gateIndex < static_cast<int32>( catalog.getGates().size() );
        if ( bGateValid == false || catalog.getClasses().empty() )
            return false;

        const BossRaidGateDef& gate = catalog.getGates()[static_cast<size_t>( gateIndex )];
        if ( _bossHealth.initialize( gate._health ) == false )
            return false;
        _bossStrike.reset( gate._strike );

        const int32 classCount = static_cast<int32>( catalog.getClasses().size() );
        _members.clear();
        _members.resize( kPartySize );
        for ( int32 index = 0; index < kPartySize; ++index )
        {
            BossRaidMember& member             = _members[static_cast<size_t>( index )];
            member._classIndex                 = ( build.getClassIndex() + index ) % classCount;
            const BossRaidClassDef&   classDef = catalog.getClasses()[static_cast<size_t>( member._classIndex )];
            const SkillTreeDef* const pTree    = trees.find( classDef._tripodTree );
            if ( pTree == nullptr )
                return false;

            // 각인 · 갈래 · 보석은 플레이어만 갖는다
            const bool bPlayer = index == 0;
            StatBlock  engraving;
            if ( bPlayer )
            {
                for ( int32 slot = 0; slot < static_cast<int32>( catalog.getEngravings().size() ); ++slot )
                {
                    engraving.merge( catalog.getEngravings()[static_cast<size_t>( slot )]._statsPerLevel, static_cast<float32>( build.getEngravingLevel( slot ) ) );
                }
            }
            member._backScale = engraving.getValue( hashed_string( BossRaidStat::kBack ) );
            member._maxHealth = classDef._maxHealth * ( 1.0f + engraving.getValue( hashed_string( BossRaidStat::kHealth ) ) );

            HealthRules rules = HealthRules::fromMaxHealth( member._maxHealth );
            if ( member._health.initialize( rules ) == false )
                return false;

            for ( int32 slot = 0; slot < static_cast<int32>( classDef._skillList.size() ); ++slot )
            {
                const BossRaidSkillDef& skill = classDef._skillList[static_cast<size_t>( slot )];
                StatBlock               stats = engraving;
                BossRaidGemType         gem   = BossRaidGemType::None;
                if ( bPlayer )
                {
                    gem = build.getGem( slot );
                    for ( const hashed_string& nodeID : build.getSkillModifiers() )
                    {
                        const bool            bOfSkill = VectorUtil::contains( skill._tripods, nodeID );
                        const SkillDef* const pNode    = bOfSkill ? pTree->findSkill( nodeID ) : nullptr;
                        if ( pNode != nullptr )
                            stats.merge( pNode->_statsPerRank );
                    }
                }
                const BossRaidGemRow& gemRow      = BossRaidGemRow::get( gem );
                const float32         gemDamage   = gemRow._pDamageBonus != nullptr ? 1.0f + catalog.getRules().*gemRow._pDamageBonus : 1.0f;
                const float32         gemCooldown = gemRow._pCooldownCut != nullptr ? 1.0f - catalog.getRules().*gemRow._pCooldownCut : 1.0f;
                const float32         cooldown    = MathUtil::max( Internal::kMinCooldownScale, 1.0f + stats.getValue( hashed_string( BossRaidStat::kCooldown ) ) );

                BossRaidSkillStats value;
                value._damage      = skill._damage * ( 1.0f + stats.getValue( hashed_string( BossRaidStat::kDamage ) ) ) * gemDamage;
                value._stagger     = skill._stagger * ( 1.0f + stats.getValue( hashed_string( BossRaidStat::kStagger ) ) );
                value._range       = skill._range + stats.getValue( hashed_string( BossRaidStat::kRange ) );
                value._cooldown    = skill._cooldown.scaledBy( cooldown * gemCooldown );
                value._destruction = skill._destruction + stats.getValue( hashed_string( BossRaidStat::kDestruction ) );
                value._bCounter    = skill._bCounter || stats.getValue( hashed_string( BossRaidStat::kCounter ) ) > 0.0f;
                member._skillList.push_back( value );
            }
            member._cooldowns.resize( member._skillList.size() );
            member._position = float2{ ( static_cast<float32>( index ) - Internal::kPartyCenter ) * Internal::kStartSpacing, -Internal::kStartDistance };
        }

        _pCatalog      = &catalog;
        _gateIndex     = gateIndex;
        _bossPosition  = float2{ 0.0f, 0.0f };
        _bossFacing    = Internal::kStartFacing;
        _patternOrigin = _bossPosition;
        _orders.clear();
        _random.setSeed( seed );
        _windup.clear();
        _gimmickTimer.clear();
        _interval.start( gate._patternInterval );
        _elapsed       = 0.0f;
        _summonGauge   = 0.0f;
        _patternIndex  = kNoIndex;
        _patternCursor = 0;
        _targetIndex   = 0;
        _gimmickIndex  = 0;
        _orderStep     = 0;
        _lastPillar    = kNoIndex;
        _revivesLeft   = gate._revives;
        _potionCount   = catalog.getRules()._potionCount;
        _grenadeCount  = catalog.getRules()._grenadeCount;
        _bombCount     = catalog.getRules()._bombCount;
        _counterCount  = 0;
        _staggerCount  = 0;
        _bEnraged      = false;
        _stage         = BossRaidPhase::Fight;
        for ( BossRaidCommand& held : _remoteCommands )
        {
            held.clearPresses(); // 준비 화면에서 누른 것이 첫 걸음에 나가지 않게
        }
        return true;
    }

    bool BossRaidEncounter::bind( const BossRaidCatalog& catalog )
    {
        const bool bShapeValid = 0 <= _gateIndex && _gateIndex < static_cast<int32>( catalog.getGates().size() ) && static_cast<int32>( _members.size() ) == kPartySize;
        if ( bShapeValid == false )
            return false;
        _pCatalog = &catalog;
        if ( _bossHealth.replaceSettings( findGate()->_health ) == false )
            return false;
        for ( BossRaidMember& member : _members )
        {
            const bool bClassValid = 0 <= member._classIndex && member._classIndex < static_cast<int32>( catalog.getClasses().size() );
            if ( bClassValid == false || member._skillList.size() != catalog.getClasses()[static_cast<size_t>( member._classIndex )]._skillList.size() )
                return false;
            HealthRules rules = HealthRules::fromMaxHealth( member._maxHealth );
            if ( member._cooldowns.size() != member._skillList.size() || member._health.replaceSettings( rules ) == false )
                return false;
        }
        return hasValidIndices();
    }

    bool BossRaidEncounter::hasValidIndices() const
    {
        const BossRaidGateDef& gate         = *findGate();
        const int32            patternCount = static_cast<int32>( gate._patterns.size() );
        const int32            gimmickCount = static_cast<int32>( gate._gimmicks.size() );
        const int32            orderCount   = static_cast<int32>( _orders.size() );
        // 예고가 차는 중이면 그 패턴이 있어야 한다(`hitPattern` 이 번호로 바로 찾는다)
        const bool bIdlePattern = _patternIndex == kNoIndex && _windup.isActive() == false;
        const bool bPattern     = bIdlePattern || ( 0 <= _patternIndex && _patternIndex < patternCount );
        const bool bGimmick     = 0 <= _gimmickIndex && _gimmickIndex <= gimmickCount;
        const bool bTarget      = 0 <= _targetIndex && _targetIndex < kPartySize;
        const bool bOrderStep   = 0 <= _orderStep && _orderStep <= orderCount;
        const bool bOrder       = bOrderStep && orderCount <= kOrderLength;
        const bool bInside      = bPattern && bGimmick && bTarget && bOrder;
        if ( bInside == false )
            return false;
        for ( const int32 pillar : _orders )
        {
            const bool bPillar = 0 <= pillar && pillar < kPillarCount;
            if ( bPillar == false )
                return false;
        }
        for ( const BossRaidMember& member : _members )
        {
            const bool bColor = 0 <= member._color && member._color < kColorCount;
            if ( bColor == false )
                return false;
        }
        if ( _stage != BossRaidPhase::Gimmick )
            return true;
        // 기믹 단계면 열린 기믹이 있고, 순서 기믹은 밟을 차례가 남아 있어야 한다(`updateGimmick` 이 그대로 찾는다)
        const BossRaidMechanicDef* const pGimmick = findGimmick();
        if ( pGimmick == nullptr )
            return false;
        return pGimmick->_type != BossRaidMechanicType::Order || ( orderCount == kOrderLength && _orderStep < orderCount );
    }

    void BossRaidEncounter::update( float32 deltaTime, const BossRaidCommand& command, bool bAutoPlay )
    {
        const bool bRunning = _pCatalog != nullptr && ( _stage == BossRaidPhase::Fight || _stage == BossRaidPhase::Gimmick );
        if ( bRunning == false )
            return;

        _elapsed += deltaTime;
        _bEnraged = _elapsed >= findGate()->_enrageTime.toSecondsFloat32();
        _bossHealth.update( GameSeconds{ deltaTime } );
        updateMembers( deltaTime, command, bAutoPlay );
        if ( _stage == BossRaidPhase::Cleared )
            return;

        if ( _stage == BossRaidPhase::Gimmick )
        {
            updateGimmick( deltaTime );
        }
        else
        {
            const BossRaidGateDef& gate  = *findGate();
            const bool             bNext = _gimmickIndex < static_cast<int32>( gate._gimmicks.size() ) && _bossHealth.isPoiseBroken() == false;
            const float32          line  = bNext ? gate._gimmicks[static_cast<size_t>( _gimmickIndex )]._healthBelow * gate._health._maxHealth : 0.0f;
            if ( bNext && _bossHealth.getHealth() <= line + BossRaidEncounterInternal::kLineTolerance )
                startGimmick();
            else
                updateBoss( deltaTime );
        }

        bool bAnyAlive = false;
        for ( const BossRaidMember& member : _members )
        {
            bAnyAlive = bAnyAlive || member._health.isAlive();
        }
        if ( bAnyAlive == false && _stage != BossRaidPhase::Wiped )
            failRaid();
    }

    bool BossRaidEncounter::commandMember( int32 memberIndex, const BossRaidCommand& command )
    {
        const bool bRemoteSeat = 1 <= memberIndex && memberIndex < kPartySize;
        if ( bRemoteSeat == false )
            return false;
        _remoteCommands[static_cast<size_t>( memberIndex )].merge( command );
        SeatMaskUtil::claim( _remoteMask, memberIndex );
        return true;
    }

    void BossRaidEncounter::releaseMember( int32 memberIndex )
    {
        const bool bRemoteSeat = 1 <= memberIndex && memberIndex < kPartySize;
        if ( bRemoteSeat == false )
            return;
        _remoteCommands[static_cast<size_t>( memberIndex )] = BossRaidCommand{};
        SeatMaskUtil::release( _remoteMask, memberIndex );
    }

    int32 BossRaidEncounter::countRemoteMembers() const
    {
        return static_cast<int32>( MathUtil::countSetBits( _remoteMask ) );
    }

    BossRaidCommand BossRaidEncounter::takeRemoteCommand( int32 index )
    {
        BossRaidCommand&      held    = _remoteCommands[static_cast<size_t>( index )];
        const BossRaidCommand command = held;
        held.clearPresses();
        return command;
    }

    void BossRaidEncounter::updateMembers( float32 deltaTime, const BossRaidCommand& command, bool bAutoPlay )
    {
        const GameSeconds frameTime{ deltaTime };
        for ( int32 index = 0; index < kPartySize; ++index )
        {
            BossRaidMember& member = _members[static_cast<size_t>( index )];
            // 쓰러져 있는 동안의 누름도 여기서 버린다(되살아난 걸음에 한꺼번에 나가지 않게)
            const bool            bRemote       = SeatMaskUtil::has( _remoteMask, index );
            const BossRaidCommand remoteCommand = bRemote ? takeRemoteCommand( index ) : BossRaidCommand{};
            member._health.update( frameTime );
            member._identity.update( frameTime );
            for ( Countdown& cooldown : member._cooldowns )
            {
                (void)cooldown.update( frameTime );
            }
            if ( member._health.isAlive() == false )
            {
                if ( member._reviveTimer.update( frameTime ) )
                    member._health.respawn();
                continue;
            }
            if ( _stage == BossRaidPhase::Cleared )
                continue;
            const bool bOwnCommand = index == 0 && bAutoPlay == false;
            if ( bOwnCommand )
                applyCommand( index, command, deltaTime );
            else
                applyCommand( index, bRemote ? remoteCommand : makeBotCommand( index ), deltaTime );
        }
    }

    BossRaidCommand BossRaidEncounter::makeBotCommand( int32 index ) const
    {
        using Internal = BossRaidEncounterInternal;

        const BossRaidMember&      member   = _members[static_cast<size_t>( index )];
        const BossRaidClassDef&    classDef = _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )];
        const BossRaidMechanicDef* pGimmick = findGimmick();
        const bool                 bLeader  = index == 0;
        const float2               right    = _bossFacing.perpendicularRight();
        const float32              side     = ( static_cast<float32>( index ) - Internal::kPartyCenter ) * Internal::kAllySpacing;
        BossRaidCommand            command;

        float2 goal        = _bossPosition - _bossFacing * ( kBossRadius + 1.0f ) + right * side;
        int32  counterSlot = BossRaidCommand::kNoSlot;
        int32  attackSlot  = BossRaidCommand::kNoSlot;
        for ( int32 slot = 0; slot < static_cast<int32>( member._skillList.size() ); ++slot )
        {
            const BossRaidSkillStats& value = member._skillList[static_cast<size_t>( slot )];
            if ( member._cooldowns[static_cast<size_t>( slot )].isActive() )
                continue;
            if ( value._bCounter )
                counterSlot = slot;
            else if ( attackSlot < 0 || value._damage > member._skillList[static_cast<size_t>( attackSlot )]._damage )
                attackSlot = slot;
        }
        // 선두의 카운터 스킬은 전투 중엔 카운터 창에만 쓴다(채움 공격으로 쓰면 장판이 뜰 때 늘 재사용 대기다). 기믹 중엔 패턴이 없어 무력화에 쓴다.
        const bool bKeepCounter = bLeader && pGimmick == nullptr;
        command._skillSlot      = attackSlot >= 0 ? attackSlot : ( bKeepCounter ? BossRaidCommand::kNoSlot : counterSlot );

        const BossRaidPatternDef* const pPattern        = findPattern();
        const bool                      bCounterPlan    = bLeader && counterSlot >= 0;
        const bool                      bCounterPattern = pPattern != nullptr && pPattern->_bCounterable;
        const bool                      bInDanger       = isInPattern( member._position ) || isInPattern( goal );
        if ( bCounterPlan && bCounterPattern )
        {
            // 카운터 창을 기다려 머리 앞에서 카운터 스킬을 낸다
            goal               = _bossPosition + _bossFacing * Internal::kCounterStand;
            command._skillSlot = isCounterWindow() ? counterSlot : BossRaidCommand::kNoSlot;
        }
        else if ( pPattern != nullptr && bInDanger )
        {
            const float2  escapeRight  = _patternForward.perpendicularRight();
            const float32 escape       = pPattern->_radius + Internal::kDodgeMargin;
            const float2  candidates[] = {
                goal,
                _patternOrigin + ( member._position - _patternOrigin ).normalized() * escape,
                member._position + escapeRight * escape,
                member._position - escapeRight * escape,
                _patternOrigin - _patternForward * escape,
            };
            for ( const float2& candidate : candidates )
            {
                const float2 clamped = Internal::clampToRadius( candidate, kArenaRadius );
                if ( isInPattern( clamped ) == false )
                {
                    goal = clamped;
                    break;
                }
            }
        }

        if ( pGimmick != nullptr )
            goal = GimmickOps::find( pGimmick->_type )._chooseGoal( *this, member, bLeader, goal );
        command._move      = ( goal - member._position ).normalizedOr( float2::Zero, Internal::kArriveDistance );
        command._bIdentity = member._identity.isReady( classDef._identity );
        if ( bLeader )
        {
            const bool bStaggerCheck = pGimmick != nullptr && pGimmick->_type == BossRaidMechanicType::Stagger;
            const bool bHurt         = member._health.getHealthRatio() < Internal::kPotionRatio;
            const bool bPartLeft     = getBrokenPartCount() < static_cast<int32>( _bossStrike.getPartCount() );
            const bool bCanBomb      = _bombCount > 0 && bPartLeft;
            if ( bHurt && _potionCount > 0 )
                command._itemSlot = 0;
            else if ( bStaggerCheck && _grenadeCount > 0 )
                command._itemSlot = 1;
            else if ( bCanBomb && findZone( member._position ) != HitZone::Front )
                command._itemSlot = 2;
            command._bSummon = getSummonRatio() >= 1.0f;
        }
        return command;
    }

    float2 BossRaidEncounter::computeMove( int32 memberIndex, const float2& position, const float2& move, float32 seconds ) const
    {
        const BossRaidMember&   member   = _members[static_cast<size_t>( memberIndex )];
        const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )];
        const float2            next     = BossRaidEncounterInternal::clampToRadius( position + move.clampedToLength( 1.0f ) * ( classDef._speed * seconds ), kArenaRadius );
        const float2            fromBoss = next - _bossPosition;
        if ( fromBoss.getLength() < kBossRadius )
            return _bossPosition + fromBoss.normalizedOr( -_bossFacing, MathUtil::kLooseEpsilon ) * kBossRadius;
        return next;
    }

    bool BossRaidEncounter::canMove( int32 memberIndex ) const
    {
        const bool bRunning = _pCatalog != nullptr && ( _stage == BossRaidPhase::Fight || _stage == BossRaidPhase::Gimmick );
        return bRunning && _members[static_cast<size_t>( memberIndex )]._health.isAlive();
    }

    void BossRaidEncounter::applyCommand( int32 index, const BossRaidCommand& command, float32 deltaTime )
    {
        BossRaidMember&         member   = _members[static_cast<size_t>( index )];
        const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )];
        member._position                 = computeMove( index, member._position, command._move, deltaTime );

        if ( command._bIdentity )
            (void)member._identity.tryActivate( classDef._identity );
        if ( command._skillSlot >= 0 )
            useSkill( index, command._skillSlot );
        if ( command._itemSlot >= 0 )
            useItem( index, command._itemSlot );
        if ( command._bSummon )
            useSummon( index );
    }

    void BossRaidEncounter::useSkill( int32 index, int32 slot )
    {
        BossRaidMember& member = _members[static_cast<size_t>( index )];
        if ( slot >= static_cast<int32>( member._skillList.size() ) || member._cooldowns[static_cast<size_t>( slot )].isActive() )
            return;
        const BossRaidSkillStats& value = member._skillList[static_cast<size_t>( slot )];
        if ( float2::getDistance( member._position, _bossPosition ) > value._range + kBossRadius )
            return;
        member._cooldowns[static_cast<size_t>( slot )].start( value._cooldown );
        strikeBoss( index, value._damage, value._stagger, value._destruction, 0.0f, value._bCounter );
    }

    void BossRaidEncounter::useItem( int32 index, int32 slot )
    {
        BossRaidMember&      member   = _members[static_cast<size_t>( index )];
        const BossRaidRules& rules    = _pCatalog->getRules();
        const bool           bNear    = float2::getDistance( member._position, _bossPosition ) <= BossRaidEncounterInternal::kItemRange;
        const bool           bPotion  = slot == 0 && _potionCount > 0;
        const bool           bGrenade = slot == 1 && _grenadeCount > 0;
        const bool           bBomb    = slot == 2 && _bombCount > 0;
        if ( bPotion && member._health.getHealthRatio() < 1.0f )
        {
            --_potionCount;
            (void)member._health.heal( rules._potionHeal );
        }
        else if ( bGrenade && bNear )
        {
            --_grenadeCount;
            strikeBoss( index, 0.0f, rules._grenadeStagger, 0.0f, 0.0f, false );
        }
        else if ( bBomb && bNear )
        {
            --_bombCount;
            strikeBoss( index, 0.0f, 0.0f, 0.0f, rules._bombPartDamage, false );
        }
    }

    void BossRaidEncounter::useSummon( int32 index )
    {
        if ( getSummonRatio() < 1.0f )
            return;
        _summonGauge = 0.0f;
        strikeBoss( index, _pCatalog->getRules()._summonDamage, _pCatalog->getRules()._summonStagger, 1.0f, 0.0f, false );
    }

    float32 BossRaidEncounter::clampToGimmickLine( float32 damage ) const
    {
        const BossRaidGateDef& gate = *findGate();
        if ( _gimmickIndex >= static_cast<int32>( gate._gimmicks.size() ) )
            return damage;
        const float32 line = gate._gimmicks[static_cast<size_t>( _gimmickIndex )]._healthBelow * gate._health._maxHealth;
        return MathUtil::min( damage, MathUtil::max( 0.0f, _bossHealth.getHealth() - line ) );
    }

    void BossRaidEncounter::strikeBoss( int32 index, float32 damage, float32 stagger, float32 destruction, float32 partDamage, bool bCounterSkill )
    {
        BossRaidMember&         member   = _members[static_cast<size_t>( index )];
        const BossRaidGateDef&  gate     = *findGate();
        const BossRaidClassDef& classDef = _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )];
        const HitZone           zone     = findZone( member._position );
        const bool              bCounter = bCounterSkill && zone == HitZone::High && isCounterWindow();

        StrikeAttack attack;
        attack._damage      = damage * member._identity.getDamageScale( classDef._identity ) * ( zone == HitZone::Back ? 1.0f + member._backScale : 1.0f );
        attack._poiseDamage = stagger;
        attack._zone        = zone;
        attack._type        = StrikeType::Slash;
        attack._bBack       = zone == HitZone::Back ? SW_TRUE : SW_FALSE;
        attack._bCounter    = bCounter ? SW_TRUE : SW_FALSE;

        StrikeResult result = _bossStrike.plan( gate._strike, _bossHealth, attack );
        if ( _stage == BossRaidPhase::Gimmick )
        {
            // 기믹 동안은 체력이 깎이지 않고, 무력화 확인 기믹만 게이지를 받는다
            const BossRaidMechanicDef* const pGimmick = findGimmick();
            result._damage                            = 0.0f;
            if ( pGimmick == nullptr || pGimmick->_type != BossRaidMechanicType::Stagger )
                result._poiseDamage = 0.0f;
        }
        result._damage = clampToGimmickLine( result._damage );

        const float32            poiseBefore = _bossHealth.getPoise();
        const HealthDamageResult applied     = _bossHealth.applyDamage( result._damage, result._poiseDamage, index );
        (void)_bossStrike.record( gate._strike, result, attack, applied._healthDamage * destruction + partDamage );

        member._damage += applied._healthDamage;
        member._stagger += MathUtil::max( 0.0f, poiseBefore - _bossHealth.getPoise() );
        member._identity.addHits( classDef._identity, 1 );
        _summonGauge = MathUtil::min( _pCatalog->getRules()._summonCapacity, _summonGauge + applied._healthDamage );

        if ( bCounter )
        {
            ++_counterCount;
            ++member._counters;
            cancelPattern();
        }
        if ( applied._bPoiseBroken == SW_TRUE )
        {
            ++_staggerCount;
            cancelPattern();
        }
        if ( applied._bDied == SW_TRUE )
        {
            cancelPattern();
            _stage = BossRaidPhase::Cleared;
        }
    }

    void BossRaidEncounter::cancelPattern()
    {
        _windup.clear();
        _patternIndex = kNoIndex;
        _interval.start( findGate()->_patternInterval );
    }

    void BossRaidEncounter::updateBoss( float32 deltaTime )
    {
        using Internal = BossRaidEncounterInternal;

        if ( _bossHealth.isPoiseBroken() )
            return;

        const GameSeconds      frameTime{ deltaTime };
        const BossRaidGateDef& gate = *findGate();
        if ( _windup.isActive() )
        {
            // 예고 동안 보스는 돌지 않는다
            if ( _windup.update( frameTime ) )
            {
                hitPattern();
                _patternIndex = kNoIndex;
                _interval.start( gate._patternInterval.scaledBy( _bEnraged ? Internal::kEnragedHasteScale : 1.0f ) );
            }
            return;
        }

        if ( _members[static_cast<size_t>( _targetIndex )]._health.isAlive() == false )
        {
            for ( int32 index = kPartySize - 1; index >= 0; --index )
            {
                if ( _members[static_cast<size_t>( index )]._health.isAlive() )
                    _targetIndex = index;
            }
        }
        const float2 toTarget = _members[static_cast<size_t>( _targetIndex )]._position - _bossPosition;
        const float2 wanted   = toTarget.normalized();
        const float2 turned   = _bossFacing + ( wanted - _bossFacing ) * MathUtil::min( 1.0f, gate._turnRate * deltaTime );
        _bossFacing           = turned.normalizedOr( wanted, MathUtil::kLooseEpsilon );
        if ( toTarget.getLength() > Internal::kBossReach )
            _bossPosition = Internal::clampToRadius( _bossPosition + wanted * ( kBossSpeed * deltaTime ), Internal::kBossRoam );

        (void)_interval.update( frameTime );
        if ( _interval.isActive() == false )
            startPattern();
    }

    void BossRaidEncounter::startPattern()
    {
        const BossRaidGateDef& gate  = *findGate();
        const int32            count = static_cast<int32>( gate._patterns.size() );

        vector<int32> aliveList;
        for ( int32 index = 0; index < kPartySize; ++index )
        {
            if ( _members[static_cast<size_t>( index )]._health.isAlive() )
                aliveList.push_back( index );
        }
        for ( int32 offset = 0; offset < count && aliveList.empty() == false; ++offset )
        {
            const int32               candidate = ( _patternCursor + offset ) % count;
            const BossRaidPatternDef& pattern   = gate._patterns[static_cast<size_t>( candidate )];
            if ( pattern._part.empty() == false && isPartBroken( pattern._part ) )
                continue;

            _targetIndex                = aliveList[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( aliveList.size() ) - 1 ) )];
            const float2 targetPosition = _members[static_cast<size_t>( _targetIndex )]._position;
            _patternOrigin              = _bossPosition;
            if ( pattern._aim == BossRaidAim::Target )
            {
                if ( pattern._shape == AreaShapeType::Circle )
                    _patternOrigin = targetPosition;
                else
                    _bossFacing = ( targetPosition - _bossPosition ).normalizedOr( _bossFacing, MathUtil::kLooseEpsilon );
            }
            _patternForward = _bossFacing;
            _patternIndex   = candidate;
            _patternCursor  = candidate + 1;
            _windup.start( pattern._windup );
            return;
        }
        _interval.start( gate._patternInterval );
    }

    void BossRaidEncounter::hitPattern()
    {
        const BossRaidPatternDef& pattern = findGate()->_patterns[static_cast<size_t>( _patternIndex )];
        const float32             damage  = pattern._damage * ( _bEnraged ? findGate()->_enrageDamageScale : 1.0f ) * computePartyGuard();
        for ( BossRaidMember& member : _members )
        {
            if ( member._health.isAlive() && isInPattern( member._position ) )
                damageMember( member, damage );
        }
    }

    void BossRaidEncounter::damageMember( BossRaidMember& member, float32 damage )
    {
        const HealthDamageResult applied = member._health.applyDamage( damage );
        member._identity.addDamageTaken( _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )]._identity, static_cast<int32>( applied._healthDamage ) );
        if ( applied._bDied != SW_TRUE )
            return;
        ++member._deaths;
        if ( _revivesLeft > 0 )
        {
            --_revivesLeft;
            member._reviveTimer.start( BossRaidEncounterInternal::kReviveDelay );
        }
    }

    bool BossRaidEncounter::hurtMember( int32 index, float32 damage )
    {
        const bool bValid = _stage == BossRaidPhase::Fight && 0 <= index && index < static_cast<int32>( _members.size() );
        if ( bValid == false || _members[static_cast<size_t>( index )]._health.isAlive() == false )
            return false;
        damageMember( _members[static_cast<size_t>( index )], damage );
        return true;
    }

    bool BossRaidEncounter::openGimmick( const hashed_string& gimmickID )
    {
        const BossRaidGateDef* const pGate = findGate();
        if ( pGate == nullptr || _stage != BossRaidPhase::Fight )
            return false;
        for ( size_t index = static_cast<size_t>( _gimmickIndex ); index < pGate->_gimmicks.size(); ++index )
        {
            const BossRaidMechanicDef& gimmick = pGate->_gimmicks[index];
            if ( gimmick._id != gimmickID )
                continue;
            (void)_bossHealth.applyDamage( MathUtil::max( 0.0f, _bossHealth.getHealth() - gimmick._healthBelow * pGate->_health._maxHealth ) );
            _gimmickIndex = static_cast<int32>( index );
            return true;
        }
        return false;
    }

    void BossRaidEncounter::fillSummonGauge()
    {
        if ( _pCatalog != nullptr )
            _summonGauge = _pCatalog->getRules()._summonCapacity;
    }

    int32 BossRaidEncounter::countAliveMembers() const
    {
        int32 count = 0;
        for ( const BossRaidMember& member : _members )
        {
            count += member._health.isAlive() ? 1 : 0;
        }
        return count;
    }

    float32 BossRaidEncounter::computePartDamage() const
    {
        float32 damage = 0.0f;
        for ( size_t index = 0; index < _bossStrike.getPartCount(); ++index )
        {
            damage += _bossStrike.getPart( index )._damage;
        }
        return damage;
    }

    void BossRaidEncounter::startGimmick()
    {
        const BossRaidMechanicDef& gimmick = findGate()->_gimmicks[static_cast<size_t>( _gimmickIndex )];
        cancelPattern();
        _stage = BossRaidPhase::Gimmick;
        _gimmickTimer.start( gimmick._duration );
        _orders.clear();
        _orderStep = 0;

        GimmickOps::find( gimmick._type )._start( *this );
    }

    void BossRaidEncounter::updateGimmick( float32 deltaTime )
    {
        const BossRaidMechanicDef& gimmick = *findGimmick();
        const GimmickOps::Row&     ops     = GimmickOps::find( gimmick._type );
        const optional<bool>       early   = ops._computeEarlyResult( *this );
        if ( early.has_value() )
        {
            finishGimmick( *early );
            return;
        }
        if ( _gimmickTimer.update( GameSeconds{ deltaTime } ) == false )
            return;
        finishGimmick( ops._isPassedAtTimeout( *this, gimmick ) );
    }

    void BossRaidEncounter::finishGimmick( bool bPassed )
    {
        _gimmickTimer.clear();
        if ( bPassed == false )
        {
            failRaid();
            return;
        }
        _stage = BossRaidPhase::Fight;
        ++_gimmickIndex;
        _interval.start( findGate()->_patternInterval );
    }

    void BossRaidEncounter::failRaid()
    {
        for ( BossRaidMember& member : _members )
        {
            if ( member._health.isAlive() )
                member._health.kill( nullopt );
            member._reviveTimer.clear();
        }
        _windup.clear();
        _patternIndex = kNoIndex;
        _stage        = BossRaidPhase::Wiped;
    }

    const BossRaidGateDef* BossRaidEncounter::findGate() const
    {
        const bool bValid = _pCatalog != nullptr && 0 <= _gateIndex && _gateIndex < static_cast<int32>( _pCatalog->getGates().size() );
        return bValid ? &_pCatalog->getGates()[static_cast<size_t>( _gateIndex )] : nullptr;
    }

    const BossRaidPatternDef* BossRaidEncounter::findPattern() const
    {
        const BossRaidGateDef* const pGate  = findGate();
        const bool                   bValid = pGate != nullptr && _windup.isActive() && 0 <= _patternIndex && _patternIndex < static_cast<int32>( pGate->_patterns.size() );
        return bValid ? &pGate->_patterns[static_cast<size_t>( _patternIndex )] : nullptr;
    }

    const BossRaidMechanicDef* BossRaidEncounter::findGimmick() const
    {
        const BossRaidGateDef* const pGate  = findGate();
        const bool                   bValid = pGate != nullptr && _stage == BossRaidPhase::Gimmick && _gimmickIndex < static_cast<int32>( pGate->_gimmicks.size() );
        return bValid ? &pGate->_gimmicks[static_cast<size_t>( _gimmickIndex )] : nullptr;
    }

    bool BossRaidEncounter::isCounterWindow() const
    {
        const BossRaidPatternDef* const pPattern = findPattern();
        return pPattern != nullptr && pPattern->_bCounterable && StrikeState::isCounter( findGate()->_strike, _windup.getRemaining(), true );
    }

    bool BossRaidEncounter::isInPattern( const float2& point ) const
    {
        // 예고가 끝나는 걸음(`hitPattern`)에도 부르므로 차는 중인지(`findPattern`)를 묻지 않고 번호로 찾는다
        const BossRaidGateDef* const pGate = findGate();
        if ( pGate == nullptr )
            return false;
        if ( _patternIndex < 0 || _patternIndex >= static_cast<int32>( pGate->_patterns.size() ) )
            return false;
        const BossRaidPatternDef& pattern = pGate->_patterns[static_cast<size_t>( _patternIndex )];

        AreaShape shape;
        shape._type        = pattern._shape;
        shape._radius      = pattern._radius;
        shape._innerRadius = pattern._innerRadius;
        shape._halfAngle   = pattern._halfAngle;
        shape._width       = pattern._width;
        return shape.containsAt( _patternOrigin, _patternForward, point );
    }

    float32 BossRaidEncounter::getSummonRatio() const
    {
        return _pCatalog == nullptr ? 0.0f : _summonGauge / _pCatalog->getRules()._summonCapacity;
    }

    int32 BossRaidEncounter::getBrokenPartCount() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _bossStrike.getPartCount(); ++index )
        {
            const BodyPartState& part = _bossStrike.getPart( index );
            count += part._bBroken == SW_TRUE || part._bSevered == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    int32 BossRaidEncounter::computeDamageRank( int32 memberIndex ) const
    {
        int32 rank = 1;
        for ( const BossRaidMember& member : _members )
        {
            rank += member._damage > _members[static_cast<size_t>( memberIndex )]._damage ? 1 : 0;
        }
        return rank;
    }

    int32 BossRaidEncounter::findMvpIndex() const
    {
        if ( _pCatalog == nullptr )
            return 0;
        const BossRaidRules& rules = _pCatalog->getRules();
        int32                best  = 0;
        float32              score = 0.0f;
        for ( int32 index = 0; index < static_cast<int32>( _members.size() ); ++index )
        {
            const BossRaidMember& member = _members[static_cast<size_t>( index )];
            const float32         value  = member._damage + member._stagger * rules._mvpStaggerWeight + static_cast<float32>( member._counters ) * rules._mvpCounterWeight;
            if ( value > score )
            {
                best  = index;
                score = value;
            }
        }
        return best;
    }

    HitZone BossRaidEncounter::findZone( const float2& point ) const
    {
        const float32 cosine = ( point - _bossPosition ).normalized().dot( _bossFacing );
        if ( cosine > BossRaidEncounterInternal::kZoneCosine )
            return HitZone::High;
        return cosine < -BossRaidEncounterInternal::kZoneCosine ? HitZone::Back : HitZone::Front;
    }

    bool BossRaidEncounter::isPartBroken( const hashed_string& partName ) const
    {
        const vector<BodyPartDef>& defs = findGate()->_strike._parts;
        for ( size_t index = 0; index < defs.size() && index < _bossStrike.getPartCount(); ++index )
        {
            if ( defs[index]._name != partName )
                continue;
            const BodyPartState& part = _bossStrike.getPart( index );
            return part._bBroken == SW_TRUE || part._bSevered == SW_TRUE;
        }
        return false;
    }

    float32 BossRaidEncounter::computePartyGuard() const
    {
        float32 guard = 1.0f;
        for ( const BossRaidMember& member : _members )
        {
            if ( member._health.isAlive() && member._identity.isActive() )
                guard = MathUtil::min( guard, _pCatalog->getClasses()[static_cast<size_t>( member._classIndex )]._partyGuard );
        }
        return guard;
    }

    int32 BossRaidEncounter::findPillar( const float2& point ) const
    {
        for ( int32 index = 0; index < kPillarCount; ++index )
        {
            if ( float2::getDistance( point, computePillarPosition( index ) ) <= kPillarRadius )
                return index;
        }
        return kNoIndex;
    }
} // namespace sw
