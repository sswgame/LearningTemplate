#include "pch.h"

#include "Engine/Animation/AnimationPlayer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Graph/AnimationGraphPlayer.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 커서가 왕복을 못 하므로 `PingPong` 은 오류를 남기고 거절한다(언리얼 · 유니티 애니메이션 클립도 왕복은 재생 쪽이 아니라 상태 그래프가 한다). */
        bool acceptLoopMode( LoopMode loopMode )
        {
            if ( loopMode != LoopMode::PingPong )
                return true;
            SW_LOG_ERROR_ID( "AnimationPlayer.PingPongUnsupported", "AnimationPlayer cannot ping-pong; use Once or Loop" );
            return false;
        }
    } // namespace

    AnimationPlayer::AnimationPlayer()
        : _arrSlot{}
        , _fadeDuration{}
        , _fadeElapsed{ 0.0f }
        , _speed{ 1.0f }
        , _inertializationHalfLife{}
        , _interruptCount{ 0 }
        , _inertializationCount{ 0 }
    {
    }

    bool AnimationPlayer::play( const IAnimationPlayable* pPlayable, LoopMode loopMode, const hashed_string& name )
    {
        if ( acceptLoopMode( loopMode ) == false )
            return false;
        _arrSlot[0]            = Slot{};
        _arrSlot[0]._pPlayable = pPlayable;
        _arrSlot[0]._name      = pPlayable != nullptr ? name : hashed_string{};
        _arrSlot[0]._loopMode  = loopMode;
        _arrSlot[1]            = Slot{};
        _fadeDuration          = Duration::zero();
        _fadeElapsed           = 0.0f;
        return true;
    }

    bool AnimationPlayer::crossfade( const IAnimationPlayable* pPlayable, Duration fadeSeconds, LoopMode loopMode, const hashed_string& name )
    {
        const bool bPlayWithoutCrossfade = pPlayable == nullptr || _arrSlot[0]._pPlayable == nullptr || fadeSeconds <= Duration::zero();
        if ( bPlayWithoutCrossfade )
            return play( pPlayable, loopMode, name );
        if ( acceptLoopMode( loopMode ) == false )
            return false;
        // 페이드 중에 또 넘어가면 지금 섞이던 다음 슬롯이 새 출발점이다(가중치가 더 큰 쪽을 남긴다). 버린 슬롯만큼 포즈가 튀므로 끊긴 횟수를 센다.
        // 포즈를 내는 쪽(스켈레탈 애니메이터)이 직전 포즈에서 이어서 섞는다.
        if ( _arrSlot[1]._pPlayable != nullptr )
            ++_interruptCount;
        if ( _arrSlot[1]._pPlayable != nullptr && getBlendAlpha() >= 0.5f )
            _arrSlot[0] = _arrSlot[1];
        _arrSlot[1]            = Slot{};
        _arrSlot[1]._pPlayable = pPlayable;
        _arrSlot[1]._name      = name;
        _arrSlot[1]._loopMode  = loopMode;
        _fadeDuration          = fadeSeconds;
        _fadeElapsed           = 0.0f;
        return true;
    }

    bool AnimationPlayer::inertialize( const IAnimationPlayable* pPlayable, Duration halfLifeSeconds, LoopMode loopMode, const hashed_string& name )
    {
        if ( play( pPlayable, loopMode, name ) == false )
            return false;
        // 재생할 것이 없거나 반감기가 없으면 풀어 낼 차이도 없다 — 그냥 바로 재생이다.
        if ( pPlayable == nullptr || halfLifeSeconds <= Duration::zero() )
            return true;
        _inertializationHalfLife = halfLifeSeconds;
        ++_inertializationCount;
        return true;
    }

    AnimationPlayerState AnimationPlayer::captureState() const
    {
        AnimationPlayerState state;
        AnimationSlotState*  arrSaved[2] = { &state._current, &state._next };
        for ( uint32 slotIndex = 0; slotIndex < 2; ++slotIndex )
        {
            const Slot&         slot  = _arrSlot[slotIndex];
            AnimationSlotState& saved = *arrSaved[slotIndex];
            saved._name               = slot._pPlayable != nullptr ? slot._name : hashed_string{};
            saved._time               = slot._cursor.getTime();
            saved._loopMode           = slot._loopMode;
            saved._bFresh             = slot._cursor.isFresh() ? SW_TRUE : SW_FALSE;
        }
        state._fade        = _fadeDuration;
        state._fadeElapsed = _fadeElapsed;
        return state;
    }

    bool AnimationPlayer::restoreState( const AnimationPlayerState& state, const IAnimationPlayableSource& source )
    {
        // 두 슬롯을 다 찾은 뒤에만 바꾼다(반쯤 되돌린 플레이어를 남기지 않는다). 저장 값은 세이브 · 리플레이 · 네트워크에서 오므로 범위도 본다.
        const bool bFadeValid = MathUtil::isFinite( state._fadeElapsed ) && state._fadeElapsed >= 0.0f && state._fade >= Duration::zero();
        if ( bFadeValid == false )
            return false;
        Slot                      arrRestored[2];
        const AnimationSlotState* arrSaved[2] = { &state._current, &state._next };
        for ( uint32 slotIndex = 0; slotIndex < 2; ++slotIndex )
        {
            const AnimationSlotState& saved = *arrSaved[slotIndex];
            if ( saved._name.empty() )
                continue;
            const IAnimationPlayable* pPlayable = source.findPlayable( saved._name );
            if ( pPlayable == nullptr || acceptLoopMode( saved._loopMode ) == false )
                return false;
            Slot& slot      = arrRestored[slotIndex];
            slot._pPlayable = pPlayable;
            slot._name      = saved._name;
            slot._loopMode  = saved._loopMode;
            if ( slot._cursor.restore( saved._time, saved._bFresh == SW_TRUE ) == false )
                return false;
        }
        const bool bFading = arrRestored[1]._pPlayable != nullptr;
        _arrSlot[0]        = arrRestored[0];
        _arrSlot[1]        = arrRestored[1];
        _fadeDuration      = bFading ? state._fade : Duration::zero();
        _fadeElapsed       = bFading ? state._fadeElapsed : 0.0f;
        return true;
    }

    bool AnimationPlayer::setCurrentLoopMode( LoopMode loopMode )
    {
        if ( acceptLoopMode( loopMode ) == false )
            return false;
        _arrSlot[0]._loopMode = loopMode;
        return true;
    }

    void AnimationPlayer::update( float32 deltaSeconds, vector<AnimationFiredNotify>* pOutListFired )
    {
        const float32 delta = MathUtil::max( deltaSeconds, 0.0f ) * _speed;
        const float32 alpha = getBlendAlpha();
        for ( uint32 slotIndex = 0; slotIndex < 2; ++slotIndex )
        {
            Slot& slot = _arrSlot[slotIndex];
            if ( slot._pPlayable == nullptr )
                continue;
            slot._lastStep = slot._cursor.advance( delta, slot._pPlayable->getPlayLength(), slot._loopMode );
            if ( pOutListFired != nullptr )
                slot._pPlayable->collectFiredNotifies( slot._lastStep, slotIndex == 0 ? 1.0f - alpha : alpha, *pOutListFired );
        }

        if ( _arrSlot[1]._pPlayable == nullptr )
            return;
        _fadeElapsed += delta;
        if ( _fadeElapsed < _fadeDuration.toSecondsFloat32() ) // 누적기 _fadeElapsed 가 float 라 견줄 때만 초로 바꾼다
            return;
        _arrSlot[0]   = _arrSlot[1];
        _arrSlot[1]   = Slot{};
        _fadeDuration = Duration::zero();
        _fadeElapsed  = 0.0f;
    }

    bool AnimationPlayer::hasFinished() const
    {
        const Slot& current = _arrSlot[0];
        if ( current._pPlayable == nullptr )
            return true;
        if ( current._loopMode == LoopMode::Loop || _arrSlot[1]._pPlayable != nullptr )
            return false;
        return current._cursor.getTime() >= current._pPlayable->getPlayLength();
    }

    float32 AnimationPlayer::getBlendAlpha() const
    {
        if ( _arrSlot[1]._pPlayable == nullptr || _fadeDuration <= Duration::zero() )
            return 0.0f;
        return MathUtil::clamp( _fadeElapsed / _fadeDuration.toSecondsFloat32(), 0.0f, 1.0f );
    }

    void AnimationPlayer::setCurrentTime( float32 time )
    {
        const float32 playLength = _arrSlot[0]._pPlayable != nullptr ? _arrSlot[0]._pPlayable->getPlayLength() : 0.0f;
        _arrSlot[0]._cursor.reset( MathUtil::clamp( time, 0.0f, MathUtil::max( playLength, 0.0f ) ) );
    }

    float32 AnimationPlayer::getCurrentNormalizedTime() const
    {
        const Slot& current = _arrSlot[0];
        return current._pPlayable != nullptr ? current._cursor.computeNormalizedTime( current._pPlayable->getPlayLength() ) : 0.0f;
    }

    void AnimationPlayer::setNormalizedTime( float32 normalizedTime )
    {
        for ( Slot& slot : _arrSlot )
        {
            if ( slot._pPlayable != nullptr )
                slot._cursor.setNormalizedTime( normalizedTime, slot._pPlayable->getPlayLength() );
        }
    }

    int32 AnimationPlayer::synchronize( AnimationPlayer* const* ppPlayer, const float32* pWeight, uint32 count )
    {
        int32   leaderIndex  = constant::invalid_index::kInt32;
        float32 leaderWeight = -1.0f;
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( ppPlayer[index] == nullptr || ppPlayer[index]->getCurrentPlayable() == nullptr )
                continue;
            if ( pWeight[index] > leaderWeight )
            {
                leaderWeight = pWeight[index];
                leaderIndex  = static_cast<int32>( index );
            }
        }
        if ( leaderIndex < 0 )
            return leaderIndex;

        const float32 phase = ppPlayer[leaderIndex]->getCurrentNormalizedTime();
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( static_cast<int32>( index ) != leaderIndex && ppPlayer[index] != nullptr )
                ppPlayer[index]->setNormalizedTime( phase );
        }
        return leaderIndex;
    }

    bool AnimationParameterSet::declare( const vector<AnimationParameterEntry>& listDeclared )
    {
        bool                            bValid = true;
        vector<AnimationParameterEntry> listMerged;
        listMerged.reserve( listDeclared.size() );
        for ( const AnimationParameterEntry& declared : listDeclared )
        {
            const AnimationParameterEntry* pSame = VectorUtil::findBy<&AnimationParameterEntry::_name>( listMerged, declared._name );
            if ( pSame != nullptr )
            {
                if ( pSame->_type != declared._type )
                {
                    SW_LOG_ERROR_ID( "AnimationParameter.TypeConflict", "animation parameter '%#' is declared twice with different types (%# and %#)", declared._name.c_str(),
                                     EnumNameCache::getEnumName( pSame->_type ), EnumNameCache::getEnumName( declared._type ) );
                    bValid = false;
                }
                continue;
            }
            listMerged.push_back( declared );
        }
        _listDeclared = listMerged;
        _bDeclared    = SW_TRUE;
        // 되살린 값(시작 전에 읽은 상태)은 같은 이름 · 종류의 키에 남긴다.
        for ( AnimationParameterEntry& merged : listMerged )
        {
            const AnimationParameterEntry* pCurrent = VectorUtil::findBy<&AnimationParameterEntry::_name>( _listEntry, merged._name );
            if ( pCurrent != nullptr && pCurrent->_type == merged._type )
                merged._value = pCurrent->_value;
        }
        _listEntry = std::move( listMerged );
        // 선언 전에 이름으로 쓴 값을 이제 적용한다 — 모르는 이름 · 트리거는 선언 뒤에 쓴 것과 같은 오류다.
        vector<AnimationParameterEntry> listPending = std::move( _listPendingByName );
        _listPendingByName.clear();
        for ( const AnimationParameterEntry& pending : listPending )
        {
            bValid = setNumberByName( pending._name, pending._value ) && bValid;
        }
        return bValid;
    }

    optional<uint32> AnimationParameterSet::findIndex( NameHash hash, AnimationParameterType type ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listEntry.size() ); ++index )
        {
            const AnimationParameterEntry& entry = _listEntry[index];
            if ( entry._name.getHash() == hash && entry._type == type )
                return index;
        }
        return nullopt;
    }

    AnimationParameterEntry* AnimationParameterSet::findEntryByName( const hashed_string& name )
    {
        return VectorUtil::findBy<&AnimationParameterEntry::_name>( _listEntry, name );
    }

    void AnimationParameterSet::store( NameHash hash, const utf8* pName, AnimationParameterType type, float32 value )
    {
        if ( _bDeclared == SW_FALSE )
            return; // 그래프를 읽는 중이다 — 선언 뒤의 틱이 다시 쓴다
        const optional<uint32> index = findIndex( hash, type );
        if ( index.has_value() == false )
            SW_LOG_ERROR_ID( "AnimationParameter.Undeclared", "animation parameter '%#' (%#) is written but the animation graph does not declare it with that type", pName, EnumNameCache::getEnumName( type ) );
        SW_ASSERT( index.has_value() );
        if ( index.has_value() )
            _listEntry[*index]._value = value;
    }

    float32 AnimationParameterSet::load( NameHash hash, const utf8* pName, AnimationParameterType type ) const
    {
        if ( _bDeclared == SW_FALSE )
            return 0.0f; // 그래프를 읽는 중이다 — 선언의 기본값도 아직 없다
        const optional<uint32> index = findIndex( hash, type );
        if ( index.has_value() == false )
            SW_LOG_ERROR_ID( "AnimationParameter.Undeclared", "animation parameter '%#' (%#) is read but the animation graph does not declare it with that type", pName, EnumNameCache::getEnumName( type ) );
        SW_ASSERT( index.has_value() );
        return index.has_value() ? _listEntry[*index]._value : 0.0f;
    }

    float32 AnimationParameterSet::getValueByName( const hashed_string& name ) const
    {
        const AnimationParameterEntry* pEntry = VectorUtil::findBy<&AnimationParameterEntry::_name>( _listEntry, name );
        if ( pEntry == nullptr )
            SW_LOG_ERROR_ID( "AnimationParameter.UndeclaredName", "animation parameter '%#' is read by name but the animation graph does not declare it", name.c_str() );
        SW_ASSERT( pEntry != nullptr );
        return pEntry != nullptr ? pEntry->_value : 0.0f;
    }

    void AnimationParameterSet::consumeTriggerByName( const hashed_string& name )
    {
        AnimationParameterEntry* pEntry = findEntryByName( name );
        SW_ASSERT( pEntry != nullptr && pEntry->_type == AnimationParameterType::Trigger ); // 그래프 로드가 트리거 전이의 키를 트리거 선언과 대조했다
        if ( pEntry != nullptr )
            pEntry->_value = 0.0f;
    }

    bool AnimationParameterSet::setNumberByName( const hashed_string& name, float32 value )
    {
        if ( _bDeclared == SW_FALSE )
        {
            // 그래프를 읽는 중이다 — 이름 쓰기는 한 번 쓰는 값이라 보관했다가 `declare` 가 적용한다(같은 이름은 나중 값).
            AnimationParameterEntry* pPending = VectorUtil::findBy<&AnimationParameterEntry::_name>( _listPendingByName, name );
            if ( pPending != nullptr )
                pPending->_value = value;
            else
                _listPendingByName.push_back( AnimationParameterEntry{ name, value, AnimationParameterType::Float } );
            return true;
        }
        AnimationParameterEntry* pEntry = findEntryByName( name );
        if ( pEntry == nullptr || pEntry->_type == AnimationParameterType::Trigger )
        {
            SW_LOG_ERROR_ID( "AnimationParameter.NotNumberName", "animation parameter '%#' is not a Float or Bool parameter the animation graph declares", name.c_str() );
            return false;
        }
        pEntry->_value = pEntry->_type == AnimationParameterType::Bool ? ( value != 0.0f ? 1.0f : 0.0f ) : value;
        return true;
    }
} // namespace sw
