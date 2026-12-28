#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionSession.h"

#include "Core/Container/EnumArray.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

namespace sw
{
    namespace
    {
        constexpr float32 kMashCompleteEpsilon = 1.0e-5f;
    } // namespace

    /** @brief 입력 방식마다의 단계 시작 · 갱신 · 진행도입니다. */
    struct InteractionSession::ModeOps
    {
        struct Row
        {
            void ( *_begin )( InteractionSession& self, const InteractionStepDef& step );
            void ( *_update )( InteractionSession& self, const InteractionStepDef& step, GameSeconds frameTime, bool bHeld, bool bPressed );
            float32 ( *_getProgress )( const InteractionSession& self, const InteractionStepDef& step );
        };

        static void beginPress( InteractionSession& self, const InteractionStepDef& )
        {
            // 누름 단계는 그 단계를 시작한 누름으로 끝난다. 첫 단계는 시작한 누름으로, 다음 단계는 다음 누름으로 끝나며 이는 `update` 에서 처리한다.
            if ( self._stepIndex == 0 )
                self.completeStep();
        }

        static void beginHold( InteractionSession& self, const InteractionStepDef& step )
        {
            if ( self._holdProgress.initialize( makeHoldDesc( step ), nullptr, 1u ) == false )
            {
                self.cancel(); // 카탈로그가 단계의 시간과 인원을 범위 안으로만 읽으므로 닿지 않는다. 닿으면 이 상호작용을 취소한다(이유는 initialize 가 남겼다)
                return;
            }
            (void)self._holdProgress.join( self._participantID );
        }

        static void beginMash( InteractionSession&, const InteractionStepDef& ) {}

        static void beginReaction( InteractionSession& self, const InteractionStepDef& step )
        {
            DeterministicRandom32 random( RandomMix::hashCoord( static_cast<int32>( self._beginCount ), self._stepIndex, self._participantID ) );
            self._reaction.start( Duration::fromSeconds( random.nextRange( step._delayMin.toSecondsFloat32(), step._delayMax.toSecondsFloat32() ) ) );
        }

        static void updatePress( InteractionSession& self, const InteractionStepDef&, GameSeconds, bool, bool bPressed )
        {
            if ( bPressed )
                self.completeStep();
        }

        static void updateHold( InteractionSession& self, const InteractionStepDef&, GameSeconds frameTime, bool bHeld, bool )
        {
            if ( bHeld == false )
            {
                // 떼면 진행은 처음부터 다시 시작한다(InteractionProgress 의 끊김 규칙). 이 상호작용은 끝난다.
                (void)self._holdProgress.leave( self._participantID );
                self.cancel();
                return;
            }
            self._holdProgress.update( frameTime );
            self._holdProgress.discardEvents(); // 세션은 진행량 · 끝남만 읽는다(알림은 쌓이지 않게 버린다)
            if ( self._holdProgress.isCompleted() )
                self.completeStep();
        }

        static void updateMash( InteractionSession& self, const InteractionStepDef& step, GameSeconds frameTime, bool, bool bPressed )
        {
            if ( bPressed )
                self._mashProgress += 1.0f / static_cast<float32>( MathUtil::max( 1, step._presses ) );
            else
                (void)DepletionUtil::take( self._mashProgress, step._decay * frameTime.count() ); // 쉬면 줄고 0 에서 멈춘다(음수 감쇠는 깎지 않는다) — 깎은 양은 쓰지 않는다
            if ( self._mashProgress >= 1.0f - kMashCompleteEpsilon )
                self.completeStep();
        }

        static void updateReaction( InteractionSession& self, const InteractionStepDef& step, GameSeconds frameTime, bool, bool bPressed )
        {
            if ( self._reaction.updateWithPress( frameTime, step._window, bPressed ) )
                self.completeStep();
            else if ( self._reaction.isActive() == false )
                self.cancel(); // 먼저 눌렀거나 놓쳤다
        }

        static float32 getPressProgress( const InteractionSession&, const InteractionStepDef& ) { return 0.0f; }

        static float32 getHoldProgress( const InteractionSession& self, const InteractionStepDef& ) { return self._holdProgress.getProgress(); }

        static float32 getMashProgress( const InteractionSession& self, const InteractionStepDef& ) { return MathUtil::saturate( self._mashProgress ); }

        static float32 getReactionProgress( const InteractionSession& self, const InteractionStepDef& step ) { return self._reaction.getOpenRatio( step._window ); }

        static const Row& getRow( InteractionInputMode mode )
        {
            static constexpr EnumArray<InteractionInputMode, Row> kRows = EnumArray<InteractionInputMode, Row>::makeKeyed( {
                {   InteractionInputMode::Press,          { &ModeOps::beginPress, &ModeOps::updatePress, &ModeOps::getPressProgress }},
                {    InteractionInputMode::Hold,             { &ModeOps::beginHold, &ModeOps::updateHold, &ModeOps::getHoldProgress }},
                {    InteractionInputMode::Mash,             { &ModeOps::beginMash, &ModeOps::updateMash, &ModeOps::getMashProgress }},
                {InteractionInputMode::Reaction, { &ModeOps::beginReaction, &ModeOps::updateReaction, &ModeOps::getReactionProgress }},
            } );
            return kRows[mode];
        }
    };

    InteractionSession::InteractionSession()
        : _pDef{}
        , _holdProgress{}
        , _eventBuffer{}
        , _participantID{ 0 }
        , _beginCount{ 0 }
        , _stepIndex{ 0 }
        , _mashProgress{ 0.0f }
        , _reaction{}
        , _state{ InteractionSessionState::Idle }
    {
    }

    bool InteractionSession::begin( shared_ptr<const InteractionDef> pDef, uint32 participantID )
    {
        if ( pDef == nullptr || pDef->_steps.empty() )
            return false;
        _pDef          = std::move( pDef );
        _participantID = participantID;
        _stepIndex     = 0;
        _state         = InteractionSessionState::Active;
        ++_beginCount;
        _eventBuffer.push( InteractionSessionEvent::Started );
        beginStep();
        return true;
    }

    InteractionRules InteractionSession::makeHoldDesc( const InteractionStepDef& step )
    {
        InteractionRules config;
        config._duration          = step._duration;
        config._maxParticipants   = step._maxParticipants;
        config._bResetOnInterrupt = SW_TRUE;
        return config;
    }

    void InteractionSession::beginStep()
    {
        const InteractionStepDef& step = _pDef->_steps[static_cast<size_t>( _stepIndex )];
        _mashProgress                  = 0.0f;
        ModeOps::getRow( step._mode )._begin( *this, step );
    }

    void InteractionSession::completeStep()
    {
        if ( _stepIndex + 1 >= getStepCount() )
        {
            _state = InteractionSessionState::Completed;
            _eventBuffer.push( InteractionSessionEvent::Completed );
            return;
        }
        ++_stepIndex;
        _eventBuffer.push( InteractionSessionEvent::StepCompleted );
        beginStep();
    }

    void InteractionSession::update( GameSeconds frameTime, bool bHeld, bool bPressed )
    {
        if ( _state != InteractionSessionState::Active )
            return;
        const InteractionStepDef& step = _pDef->_steps[static_cast<size_t>( _stepIndex )];
        ModeOps::getRow( step._mode )._update( *this, step, frameTime, bHeld, bPressed );
    }

    void InteractionSession::cancel()
    {
        if ( _state != InteractionSessionState::Active )
            return;
        _state = InteractionSessionState::Cancelled;
        _eventBuffer.push( InteractionSessionEvent::Cancelled );
    }

    float32 InteractionSession::getStepProgress() const
    {
        const InteractionStepDef* pStep = getStep();
        if ( pStep == nullptr )
            return _state == InteractionSessionState::Completed ? 1.0f : 0.0f;
        return ModeOps::getRow( pStep->_mode )._getProgress( *this, *pStep );
    }

    bool InteractionSession::isReactionOpen() const
    {
        const InteractionStepDef* pStep = getStep();
        return pStep != nullptr && pStep->_mode == InteractionInputMode::Reaction && _reaction.isOpen();
    }

    const InteractionStepDef* InteractionSession::getStep() const
    {
        if ( _state != InteractionSessionState::Active || _pDef == nullptr )
            return nullptr;
        return &_pDef->_steps[static_cast<size_t>( _stepIndex )];
    }

    void InteractionSession::pollEvents( vector<InteractionSessionEvent>& outEvents )
    {
        _eventBuffer.takeAll( outEvents );
    }

    void InteractionSession::serializeState( StateIO& io, shared_ptr<const InteractionDef> def )
    {
        io.enumValue( _state, InteractionSessionState::Cancelled );
        io.value( _participantID );
        io.value( _beginCount );
        io.value( _stepIndex );
        io.value( _mashProgress );
        io.reflected( _reaction );
        // 꺼내지 않은 이벤트(틱 뒤 취소가 넣은 Cancelled 같은 것)는 다음 틱이 처리한다. 빠뜨리면 복원 뒤 그 처리가 사라진다.
        vector<InteractionSessionEvent> events;
        if ( io.isWriting() )
            events = _eventBuffer.getPending();
        io.list( events, 1u, [&io]( InteractionSessionEvent& event )
        { io.enumValue( event, InteractionSessionEvent::Cancelled ); } );
        if ( io.isReading() )
        {
            _pDef = std::move( def );
            _eventBuffer.clear();
            for ( const InteractionSessionEvent event : events )
            {
                _eventBuffer.push( event );
            }
            const bool bStepFits = _pDef != nullptr && 0 <= _stepIndex && _stepIndex < getStepCount();
            io.validate( _state != InteractionSessionState::Active || bStepFits );
            // 꺼내지 않은 완료 · 취소 이벤트는 다음 틱이 정의의 효과를 건다. 끝나고 이벤트도 비운 세션만 정의 없이 받는다.
            io.validate( events.empty() || _pDef != nullptr );
        }
        // 누르고 있기 진행은 그 단계에서만 쓴다. 규칙은 단계가 정하므로 읽기 전에 단계 시작과 같은 규칙으로 초기화한다.
        const InteractionStepDef* pStep = io.isOk() ? getStep() : nullptr;
        if ( pStep == nullptr || pStep->_mode != InteractionInputMode::Hold )
            return;
        if ( io.isReading() && _holdProgress.initialize( makeHoldDesc( *pStep ), nullptr, 1u ) == false )
        {
            io.fail();
            return;
        }
        io.value( _holdProgress );
    }
} // namespace sw
