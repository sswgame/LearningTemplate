#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRelicState.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AdventureRelicStateInternal
        {
            static constexpr uint32 kPowerCount = static_cast<uint32>( AdventurePower::Mirror ) + 1;
            static constexpr uint32 kSongCount  = static_cast<uint32>( AdventureSong::Homeward ) + 1;
            static constexpr uint32 kMaskCount  = static_cast<uint32>( AdventureMask::Stone ) + 1;

            static bool isWithin( const float2& a, const float2& b, float32 radius ) { return float2::getDistanceSquared( a, b ) <= radius * radius; }

            /** @brief 길을 막고, 올라설 수 있고, 폭탄에 부서지는 물체인지입니다. */
            static bool isSolid( AdventurePropType type ) { return type == AdventurePropType::Rock || type == AdventurePropType::Ice; }

            /** @brief 표에 없는 물체(기둥 · 불러낸 것)의 id `<머리>_<번호>` 입니다. */
            static hashed_string makeSerialID( const utf8* pHead, int32 serial )
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#_%#", pHead, serial );
                return hashed_string( builder.view() );
            }

            static AdventurePropState makeProp( const hashed_string& id, AdventurePropType type, const float2& position )
            {
                AdventurePropState prop;
                prop._id       = id;
                prop._type     = type;
                prop._position = position;
                prop._listTrail.push_back( position );
                return prop;
            }
        };
    } // namespace

    void AdventureRelicState::placeProps( const AdventureRegionCatalog& regions )
    {
        _listProp.clear();
        for ( const AdventureRegionDef& region : regions.getAll() )
        {
            for ( const AdventurePropDef& def : region._listProp )
            {
                _listProp.push_back( AdventureRelicStateInternal::makeProp( def._id, def._type, def._position ) );
            }
        }
        _heldProp    = hashed_string{};
        _frozenProp  = hashed_string{};
        _recallProp  = hashed_string{};
        _ridingProp  = hashed_string{};
        _momentum    = float2{ 0.0f, 0.0f };
        _copyCount   = 0;
        _brokenCount = 0;
        _bBombSet    = SW_FALSE;
        land();
    }

    void AdventureRelicState::land()
    {
        _bHigh      = SW_FALSE;
        _bAscending = SW_FALSE;
        _bGliding   = SW_FALSE;
        _altitude   = 0.0f;
    }

    AdventureStaminaAction AdventureRelicState::chooseStaminaAction( const AdventureBodyInput& input ) const
    {
        if ( input._bClimbing )
            return AdventureStaminaAction::Climb;
        if ( _bGliding == SW_TRUE )
            return AdventureStaminaAction::Glide;
        if ( _altitude > 0.0f || isRiding() )
            return AdventureStaminaAction::Idle; // 천장 · 바위 위에 섰거나 장치가 나른다
        if ( input._bInWater )
            return AdventureStaminaAction::Swim;
        return input._bSprint ? AdventureStaminaAction::Sprint : AdventureStaminaAction::Idle;
    }

    void AdventureRelicState::updateAltitude( const AdventureRelicRules& rules, const float2& position, const AdventureLiftInput& input, float32 deltaTime )
    {
        if ( _bAscending == SW_TRUE && AdventureRelicStateInternal::isWithin( position, _ascendAnchor, rules._reach ) == false )
            _bAscending = SW_FALSE; // 천장 밖으로 걸어 나가면 떨어진다
        const bool    bOverProp = _altitude >= kPropTopHeight && isOverSolidProp( position );
        const float32 floor     = bOverProp ? kPropTopHeight : 0.0f;
        const bool    bLifted   = input._bUpdraft && input._bCanGlide;
        float32       target    = floor;
        float32       speed     = rules._ascendSpeed;
        if ( _bAscending == SW_TRUE )
        {
            _bGliding = SW_FALSE;
            target    = rules._ascendHeight;
        }
        else if ( input._bClimbing )
        {
            _bGliding = SW_FALSE;
            target    = kPropTopHeight;
            speed     = rules._climbSpeed;
        }
        else if ( bLifted )
        {
            _bGliding = SW_TRUE;
            target    = MathUtil::max( floor, rules._updraftHeight );
            speed     = rules._updraftSpeed;
        }
        else if ( _bGliding == SW_TRUE && input._bCanGlide )
        {
            speed = rules._glideFallSpeed;
        }
        const float32 step = speed * deltaTime;
        _altitude          = MathUtil::clamp( target, _altitude - step, _altitude + step );
        if ( _altitude <= floor || input._bCanGlide == false )
            _bGliding = SW_FALSE; // 내려섰거나 지구력이 다해 떨어진다
        const bool bOnTop = _bAscending == SW_TRUE && _altitude >= rules._ascendHeight;
        _bHigh            = bOnTop ? SW_TRUE : SW_FALSE;
    }

    bool AdventureRelicState::isOverSolidProp( const float2& position ) const
    {
        return ContainerUtil::containsIf( _listProp, [&position]( const AdventurePropState& prop )
        { return AdventureRelicStateInternal::isSolid( prop._type ) && AdventureRelicStateInternal::isWithin( position, prop._position, kBlockRadius ); } );
    }

    void AdventureRelicState::reset( const AdventureRegionCatalog& regions, const AdventureRelicRules& rules )
    {
        placeProps( regions );
        _stasisRemaining.clear();
        _surfRemaining.clear();
        _clock         = 0.0f;
        _trailElapsed  = 0.0f;
        _rewindElapsed = 0.0f;
        _strikeElapsed = 0.0f;
        _day           = 0;
        _loopCount     = 0;
        _pillarSerial  = 0;
        _surfCharges   = rules._surfCharges;
        _power         = AdventurePower::Magnet;
        _song          = AdventureSong::Dusk;
        _mask          = AdventureMask::None;
        _bCopied       = SW_FALSE;
        _bFused        = SW_FALSE;
        _bStorm        = SW_FALSE;
        _bStowed       = SW_FALSE;
        _bSparking     = SW_FALSE;
        _racePlate     = hashed_string{};
        _raceRemaining.clear();
    }

    void AdventureRelicState::cyclePower()
    {
        _power   = static_cast<AdventurePower>( ( static_cast<uint32>( _power ) + 1 ) % AdventureRelicStateInternal::kPowerCount );
        _bCopied = SW_FALSE;
    }

    const AdventurePropState* AdventureRelicState::findProp( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&AdventurePropState::_id>( _listProp, id );
    }

    AdventurePropState* AdventureRelicState::findMutableProp( const hashed_string& id )
    {
        return VectorUtil::findBy<&AdventurePropState::_id>( _listProp, id );
    }

    void AdventureRelicState::removeProp( const hashed_string& id )
    {
        const hashed_string goneID = id; // `id` 가 지울 물체의 칸일 수 있다
        if ( VectorUtil::removeSingleBy<&AdventurePropState::_id>( _listProp, goneID ) == 0 )
            return;
        for ( hashed_string* pHolder : { &_heldProp, &_frozenProp, &_ridingProp, &_recallProp } )
        {
            if ( *pHolder == goneID )
                *pHolder = hashed_string{};
        }
        for ( AdventurePropState& follower : _listProp )
        {
            if ( follower._root == goneID )
                follower._root = hashed_string{};
        }
    }

    int32 AdventureRelicState::computeScheduleMinute( const AdventureRelicRules& rules ) const
    {
        const int32   days     = _loopCount * rules._loopDayCount + _day;
        const float32 fraction = _clock / rules._dayLength.toSecondsFloat32();
        return days * constant::time::kMinutesPerDay + kDayStartHour * constant::time::kMinutesPerHour +
               static_cast<int32>( fraction * static_cast<float32>( constant::time::kMinutesPerDay ) );
    }

    template <typename TAccept>
    AdventurePropState* AdventureRelicState::findNearest( const float2& position, float32 reach, const TAccept& accept )
    {
        AdventurePropState* pNearest        = nullptr;
        float32             nearestDistance = reach * reach;
        for ( AdventurePropState& prop : _listProp )
        {
            const bool bSkipped = prop._type == AdventurePropType::Ceiling || accept( prop ) == false;
            if ( bSkipped )
                continue;
            const float32 distance = float2::getDistanceSquared( prop._position, position );
            if ( distance > nearestDistance )
                continue;
            pNearest        = &prop;
            nearestDistance = distance;
        }
        return pNearest;
    }

    AdventureRelicUseResult AdventureRelicState::useAttach( const AdventureRelicRules& rules, const float2& position )
    {
        AdventureRelicUseResult useResult;
        if ( isRiding() )
        {
            useResult._propID = _ridingProp;
            useResult._result = AdventureRelicResult::Left;
            _ridingProp       = hashed_string{};
            return useResult;
        }
        // 곁에 이미 만든 장치(붙은 것이 있는 뿌리)가 있으면 올라탄다.
        const auto hasFollower = [this]( const AdventurePropState& candidate )
        {
            for ( const AdventurePropState& prop : _listProp )
            {
                if ( prop._root == candidate._id )
                    return true;
            }
            return false;
        };
        if ( const AdventurePropState* const pDevice = findNearest( position, rules._reach, hasFollower ) )
        {
            _ridingProp       = pDevice->_id;
            useResult._propID = pDevice->_id;
            useResult._result = AdventureRelicResult::Boarded;
            return useResult;
        }
        const auto isFree = []( const AdventurePropState& prop )
        { return prop._root.empty(); };
        AdventurePropState* pRoot = findNearest( position, rules._reach, isFree );
        if ( pRoot == nullptr )
            return useResult;
        const auto isOther = [pRoot, &rules]( const AdventurePropState& prop )
        { return &prop != pRoot && prop._root.empty() && AdventureRelicStateInternal::isWithin( prop._position, pRoot->_position, rules._attachDistance ); };
        AdventurePropState* const pPart = findNearest( position, rules._reach + rules._attachDistance, isOther );
        if ( pPart == nullptr )
            return useResult;
        pPart->_root      = pRoot->_id;
        pPart->_offset    = pPart->_position - pRoot->_position;
        useResult._propID = pRoot->_id;
        useResult._result = AdventureRelicResult::Attached;
        return useResult;
    }

    AdventureRelicUseResult AdventureRelicState::useCopy( const AdventureRelicRules& rules, const float2& position, const float2& forward )
    {
        AdventureRelicUseResult useResult;
        if ( _bCopied == SW_FALSE )
        {
            const auto any = []( const AdventurePropState& )
            { return true; };
            const AdventurePropState* const pSeen = findNearest( position, rules._reach, any );
            if ( pSeen == nullptr )
                return useResult;
            _copiedType       = pSeen->_type;
            _bCopied          = SW_TRUE;
            useResult._propID = pSeen->_id;
            useResult._result = AdventureRelicResult::Remembered;
            return useResult;
        }
        if ( _copyCount >= rules._maxCopyCount )
        {
            useResult._result = AdventureRelicResult::CopyLimit;
            return useResult;
        }
        ++_copyCount;
        const float2        point = position + forward * rules._holdDistance;
        const hashed_string id    = AdventureRelicStateInternal::makeSerialID( "copy", _copyCount );
        _listProp.push_back( AdventureRelicStateInternal::makeProp( id, _copiedType, point ) );
        useResult._propID = id;
        useResult._point  = point;
        useResult._result = AdventureRelicResult::Summoned;
        return useResult;
    }

    AdventureRelicUseResult AdventureRelicState::useBomb( const AdventureRelicRules& rules, const float2& position )
    {
        AdventureRelicUseResult useResult;
        if ( _bBombSet == SW_FALSE )
        {
            _bomb             = position;
            _bBombSet         = SW_TRUE;
            useResult._point  = position;
            useResult._result = AdventureRelicResult::BombPlaced;
            return useResult;
        }
        _bBombSet         = SW_FALSE;
        useResult._point  = _bomb;
        useResult._result = AdventureRelicResult::BombBurst;
        for ( size_t propIndex = _listProp.size(); propIndex > 0; --propIndex ) // 뒤에서부터 — 지워도 남은 번호가 밀리지 않는다
        {
            AdventurePropState& prop = _listProp[propIndex - 1];
            if ( AdventureRelicStateInternal::isWithin( prop._position, _bomb, rules._bombRadius ) == false )
                continue;
            if ( AdventureRelicStateInternal::isSolid( prop._type ) )
            {
                removeProp( prop._id );
                ++_brokenCount;
                continue;
            }
            // 나머지는 폭심에서 밀려난다(폭심에 겹친 것은 방향이 없어 그대로다).
            const float2  away     = prop._position - _bomb;
            const float32 distance = away.getLength();
            if ( distance > MathUtil::kLooseEpsilon && prop._type != AdventurePropType::Ceiling )
                prop._velocity = away * ( rules._strikeSpeed / distance );
        }
        return useResult;
    }

    AdventureRelicUseResult AdventureRelicState::useSong( const AdventureRelicRules& rules )
    {
        AdventureRelicUseResult useResult;
        useResult._result = AdventureRelicResult::SongPlayed;
        useResult._propID = hashed_string( getEnumName( _song ) );
        switch ( _song )
        {
            case AdventureSong::Dusk:
            {
                _clock = rules._dayLength.toSecondsFloat32() * 0.5f;
                break;
            }
            case AdventureSong::Sunrise:
            {
                ++_day;
                _clock = 0.0f;
                break;
            }
            case AdventureSong::Storm:
            {
                _bStorm        = _bStorm == SW_TRUE ? SW_FALSE : SW_TRUE;
                _strikeElapsed = 0.0f;
                break;
            }
            case AdventureSong::Homeward:
            {
                break; // 자리를 옮기는 것은 디렉터다
            }
        }
        _song = static_cast<AdventureSong>( ( static_cast<uint32>( _song ) + 1 ) % AdventureRelicStateInternal::kSongCount );
        return useResult;
    }

    AdventureRelicUseResult AdventureRelicState::usePower( const AdventureRelicRules& rules, const float2& position, const float2& forward )
    {
        AdventureRelicUseResult useResult;
        const auto              report = [&useResult]( const AdventurePropState& prop, AdventureRelicResult result )
        {
            useResult._propID = prop._id;
            useResult._point  = prop._position;
            useResult._result = result;
        };
        switch ( _power )
        {
            case AdventurePower::Magnet:
            {
                if ( const AdventurePropState* const pHeld = findProp( _heldProp ) )
                {
                    report( *pHeld, AdventureRelicResult::Dropped );
                    _heldProp = hashed_string{};
                    break;
                }
                const auto isMetal = [this]( const AdventurePropState& prop )
                { return prop._type == AdventurePropType::Metal && prop._id != _frozenProp; }; // 멈춘 것은 들리지 않는다
                if ( const AdventurePropState* const pMetal = findNearest( position, rules._reach, isMetal ) )
                {
                    _heldProp = pMetal->_id;
                    report( *pMetal, AdventureRelicResult::Grabbed );
                }
                break;
            }
            case AdventurePower::Stasis:
            {
                if ( const AdventurePropState* const pFrozen = findProp( _frozenProp ) )
                {
                    _momentum = _momentum + forward * rules._strikeSpeed;
                    report( *pFrozen, AdventureRelicResult::Struck );
                    break;
                }
                const auto isLoose = [this]( const AdventurePropState& prop )
                { return prop._id != _heldProp; };
                AdventurePropState* pTarget = findNearest( position, rules._reach, isLoose );
                if ( pTarget == nullptr )
                    break;
                pTarget->_velocity = float2{ 0.0f, 0.0f };
                _frozenProp        = pTarget->_id;
                _momentum          = float2{ 0.0f, 0.0f };
                _stasisRemaining.start( rules._stasisDuration );
                report( *pTarget, AdventureRelicResult::Froze );
                break;
            }
            case AdventurePower::Recall:
            {
                const auto hasPast = []( const AdventurePropState& prop )
                { return prop._listTrail.size() > 1; };
                if ( const AdventurePropState* const pTarget = findNearest( position, rules._reach, hasPast ) )
                {
                    _recallProp    = pTarget->_id;
                    _rewindElapsed = 0.0f;
                    report( *pTarget, AdventureRelicResult::Recalling );
                }
                break;
            }
            case AdventurePower::IcePillar:
            {
                useResult._point  = position + forward * rules._holdDistance;
                useResult._result = AdventureRelicResult::IceRequested;
                break;
            }
            case AdventurePower::Bomb:
            {
                return useBomb( rules, position );
            }
            case AdventurePower::Fuse:
            {
                const auto any = []( const AdventurePropState& )
                { return true; };
                if ( const AdventurePropState* const pPart = findNearest( position, rules._reach, any ) )
                {
                    _fusedType = pPart->_type;
                    _bFused    = SW_TRUE;
                    report( *pPart, AdventureRelicResult::Fused );
                    removeProp( useResult._propID ); // 여기부터 pPart 는 없다
                }
                break;
            }
            case AdventurePower::Attach:
            {
                return useAttach( rules, position );
            }
            case AdventurePower::Copy:
            {
                return useCopy( rules, position, forward );
            }
            case AdventurePower::Song:
            {
                return useSong( rules );
            }
            case AdventurePower::Mask:
            {
                _mask             = static_cast<AdventureMask>( ( static_cast<uint32>( _mask ) + 1 ) % AdventureRelicStateInternal::kMaskCount );
                useResult._propID = hashed_string( getEnumName( _mask ) );
                useResult._result = AdventureRelicResult::MaskChanged;
                break;
            }
            case AdventurePower::Ascend:
            {
                if ( _bAscending == SW_TRUE )
                {
                    _bAscending       = SW_FALSE;
                    _bHigh            = SW_FALSE;
                    useResult._result = AdventureRelicResult::Descended;
                    break;
                }
                for ( const AdventurePropState& prop : _listProp )
                {
                    const bool bAbove = prop._type == AdventurePropType::Ceiling && AdventureRelicStateInternal::isWithin( prop._position, position, rules._reach );
                    if ( bAbove == false )
                        continue;
                    _bAscending   = SW_TRUE;
                    _ascendAnchor = prop._position;
                    report( prop, AdventureRelicResult::Ascended );
                    break;
                }
                break;
            }
            case AdventurePower::ShieldSurf:
            {
                if ( _surfCharges <= 0 )
                {
                    useResult._result = AdventureRelicResult::ShieldWorn;
                    break;
                }
                --_surfCharges;
                _surfRemaining.start( rules._surfDuration );
                useResult._result = AdventureRelicResult::Surfing;
                break;
            }
            case AdventurePower::Mirror:
            {
                useResult._point  = position;
                useResult._result = AdventureRelicResult::MirrorRequested;
                break;
            }
        }
        return useResult;
    }

    void AdventureRelicState::recordTrail()
    {
        for ( AdventurePropState& prop : _listProp )
        {
            const bool bStill = prop._id == _recallProp || prop._listTrail.empty() ||
                                AdventureRelicStateInternal::isWithin( prop._position, prop._listTrail.back(), kTrailSpacing );
            if ( bStill )
                continue;
            VectorUtil::pushKeepingLast( prop._listTrail, prop._position, kMaxTrail );
        }
    }

    AdventureRelicStepResult AdventureRelicState::update( const AdventureRelicRules& rules, const AdventureRegionCatalog& regions, const float2& position, const float2& forward,
                                                          float32 deltaTime, bool bMetalGear )
    {
        AdventureRelicStepResult tick;
        (void)_surfRemaining.update( GameSeconds{ deltaTime } ); // 남았는지는 isActive 로 본다
        (void)_raceRemaining.update( GameSeconds{ deltaTime } );
        if ( _frozenProp.empty() == false )
        {
            (void)_stasisRemaining.update( GameSeconds{ deltaTime } );
            if ( _stasisRemaining.isActive() == false )
            {
                if ( AdventurePropState* const pFrozen = findMutableProp( _frozenProp ) )
                    pFrozen->_velocity = _momentum;
                _frozenProp = hashed_string{};
                _momentum   = float2{ 0.0f, 0.0f };
            }
        }
        if ( AdventurePropState* const pHeld = findMutableProp( _heldProp ) )
            pHeld->_position = position + forward * rules._holdDistance;
        if ( AdventurePropState* const pRidden = findMutableProp( _ridingProp ) )
            pRidden->_position = position;
        const float32 keep = MathUtil::max( 0.0f, 1.0f - rules._drag * deltaTime );
        for ( AdventurePropState& prop : _listProp )
        {
            const float32 speedSquared = prop._velocity._x * prop._velocity._x + prop._velocity._y * prop._velocity._y;
            const bool    bMoving      = prop._id != _frozenProp && speedSquared > kStillSpeed * kStillSpeed;
            if ( bMoving == false )
            {
                prop._velocity = float2{ 0.0f, 0.0f };
                continue;
            }
            const float2 next = prop._position + prop._velocity * deltaTime;
            if ( regions.findAt( next ) == nullptr )
            {
                prop._velocity = float2{ 0.0f, 0.0f }; // 지역이 땅이다 — 밖으로 날아가 퍼즐 물체를 잃지 않는다
                continue;
            }
            prop._position = next;
            prop._velocity = prop._velocity * keep;
        }
        if ( _recallProp.empty() == false )
        {
            _rewindElapsed += deltaTime;
            AdventurePropState* const pRecalled = findMutableProp( _recallProp );
            while ( pRecalled != nullptr && _rewindElapsed >= kRewindStep )
            {
                if ( pRecalled->_listTrail.size() <= 1 )
                    break;
                _rewindElapsed -= kRewindStep;
                pRecalled->_listTrail.pop_back();
                pRecalled->_position = pRecalled->_listTrail.back();
                pRecalled->_velocity = float2{ 0.0f, 0.0f };
            }
            if ( pRecalled == nullptr || pRecalled->_listTrail.size() <= 1 )
                _recallProp = hashed_string{};
        }
        // 붙은 것은 뿌리를 따라간다.
        for ( AdventurePropState& prop : _listProp )
        {
            if ( prop._root.empty() )
                continue;
            if ( const AdventurePropState* const pRoot = findProp( prop._root ) )
                prop._position = pRoot->_position + prop._offset;
        }
        _trailElapsed += deltaTime;
        const float32 trailInterval = kTrailInterval.toSecondsFloat32();
        if ( _trailElapsed >= trailInterval )
        {
            _trailElapsed -= trailInterval;
            recordTrail();
        }
        const AdventurePropState* const pHeldMetal = findProp( _heldProp );
        const bool                      bWearing   = _bStowed == SW_FALSE && ( bMetalGear || ( _bFused == SW_TRUE && _fusedType == AdventurePropType::Metal ) );
        const bool                      bAttracts  = ( pHeldMetal != nullptr && pHeldMetal->_type == AdventurePropType::Metal ) || bWearing;
        _bSparking                                 = SW_FALSE;
        if ( _bStorm == SW_TRUE )
        {
            _strikeElapsed += deltaTime;
            const float32 interval = rules._strikeInterval.toSecondsFloat32();
            if ( bAttracts && _strikeElapsed >= interval - rules._strikeWarning.toSecondsFloat32() )
                _bSparking = SW_TRUE;
            if ( _strikeElapsed >= interval )
            {
                _strikeElapsed = 0.0f;
                if ( bAttracts )
                {
                    tick._bStruckPlayer = true;
                }
                else
                {
                    const auto isMetal = []( const AdventurePropState& prop )
                    { return prop._type == AdventurePropType::Metal; };
                    if ( const AdventurePropState* const pMetal = findNearest( position, rules._reach * 2.0f, isMetal ) )
                    {
                        tick._bStruckGround     = true;
                        tick._groundStrikePoint = pMetal->_position;
                    }
                }
            }
        }
        const float32 dayLength = rules._dayLength.toSecondsFloat32();
        _clock += deltaTime;
        if ( _clock >= dayLength )
        {
            _clock -= dayLength;
            ++_day;
        }
        if ( _day >= rules._loopDayCount )
        {
            _day = 0;
            ++_loopCount;
            placeProps( regions );
            _surfCharges  = rules._surfCharges;
            tick._bLooped = true;
        }
        return tick;
    }

    void AdventureRelicState::raisePillar( const float2& point )
    {
        if ( countPillar() >= kMaxPillarCount )
        {
            // 가장 오래된 것이 앞에 있다
            if ( const AdventurePropState* const pOldest = VectorUtil::findBy<&AdventurePropState::_type>( _listProp, AdventurePropType::Ice ) )
                removeProp( pOldest->_id );
        }
        ++_pillarSerial;
        _listProp.push_back( AdventureRelicStateInternal::makeProp( AdventureRelicStateInternal::makeSerialID( "pillar", _pillarSerial ), AdventurePropType::Ice, point ) );
    }

    bool AdventureRelicState::isPlateWeighed( const AdventurePuzzleDef& plate, const float2& playerPosition ) const
    {
        const bool bPlayerOn = AdventureRelicStateInternal::isWithin( playerPosition, plate._position, plate._radius );
        if ( plate._bHigh )
            return bPlayerOn && _bHigh == SW_TRUE;
        const bool bStoneStanding = _mask == AdventureMask::Stone && _altitude <= 0.0f; // 떠 있거나 올라서 있으면 누르지 않는다
        if ( bPlayerOn && bStoneStanding )
            return true;
        for ( const AdventurePropState& prop : _listProp )
        {
            // 손에 든 것은 아직 내려놓지 않았다.
            const bool bResting = prop._type != AdventurePropType::Ceiling && prop._id != _heldProp &&
                                  AdventureRelicStateInternal::isWithin( prop._position, plate._position, plate._radius );
            if ( bResting )
                return true;
        }
        return false;
    }

    bool AdventureRelicState::updateRace( const AdventurePuzzleDef& plate, const float2& position )
    {
        if ( AdventureRelicStateInternal::isWithin( position, plate._position, plate._radius ) )
        {
            _racePlate = plate._id; // 출발 자리에 있는 동안은 시간이 줄지 않는다
            _raceRemaining.start( plate._timeLimit );
            return false;
        }
        return _racePlate == plate._id && _raceRemaining.isActive() && AdventureRelicStateInternal::isWithin( position, plate._end, plate._radius );
    }

    bool AdventureRelicState::isBlocked( const float2& from, const float2& to ) const
    {
        if ( _bHigh == SW_TRUE || _altitude >= kPropTopHeight )
            return false;
        for ( const AdventurePropState& prop : _listProp )
        {
            const bool bSolid  = AdventureRelicStateInternal::isSolid( prop._type );
            const bool bRidden = isRiding() && ( prop._id == _ridingProp || prop._root == _ridingProp );
            if ( bSolid == false || bRidden )
                continue;
            const bool bEntering = AdventureRelicStateInternal::isWithin( to, prop._position, kBlockRadius ) &&
                                   AdventureRelicStateInternal::isWithin( from, prop._position, kBlockRadius ) == false;
            if ( bEntering )
                return true;
        }
        return false;
    }

    float32 AdventureRelicState::computeSpeedScale( const AdventureRelicRules& rules ) const
    {
        float32 scale = 1.0f;
        if ( isRiding() )
            scale *= rules._rideSpeedScale;
        if ( _surfRemaining.isActive() )
            scale *= rules._surfSpeedScale;
        if ( _mask == AdventureMask::Swift )
            scale *= rules._swiftSpeedScale;
        return scale;
    }

    int32 AdventureRelicState::computeGuardQuarters( const AdventureRelicRules& rules ) const
    {
        return _mask == AdventureMask::Stone ? rules._stoneGuardQuarters : 0;
    }

    int32 AdventureRelicState::computeFuseBonus( const AdventureRelicRules& rules ) const
    {
        if ( _bFused == SW_FALSE )
            return 0;
        switch ( _fusedType )
        {
            case AdventurePropType::Metal:
                return rules._metalFuseBonus;
            case AdventurePropType::Rock:
            case AdventurePropType::Ice:
                return rules._rockFuseBonus;
            case AdventurePropType::Wood:
            case AdventurePropType::Ceiling:
                return rules._woodFuseBonus;
        }
        return 0;
    }

    int32 AdventureRelicState::countPillar() const
    {
        int32 count = 0;
        for ( const AdventurePropState& prop : _listProp )
        {
            if ( prop._type == AdventurePropType::Ice )
                ++count;
        }
        return count;
    }
} // namespace sw
