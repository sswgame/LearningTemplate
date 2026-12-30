#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSeatNetSessionField{};
        template <>
        constexpr PrivateField<&SeatNetSessionComponent::_toneSequence> kSeatNetSessionField<struct ToneSequence>{};
        template <>
        constexpr PrivateField<&SeatNetSessionComponent::_toneEncoder> kSeatNetSessionField<struct ToneEncoder>{};

        constexpr uint32  kToneEpoch     = 0xFFFFFFFFu; ///< 시험음의 흐름 번호(연결 · 호스트와 겹치지 않는다)
        constexpr float32 kToneHertz     = 440.0f;
        constexpr float32 kToneAmplitude = 8000.0f;

        /** @brief 마이크 없이 소리 길을 확인하는 사인파 프레임 하나입니다. @p firstSample 부터 이어지는 위상입니다. */
        vector<int16> makeToneFrame( uint32 firstSample )
        {
            vector<int16> frame( VoiceChatFormat::kFrameSamples );
            for ( uint32 index = 0; index < VoiceChatFormat::kFrameSamples; ++index )
            {
                const float32 seconds = static_cast<float32>( firstSample + index ) / static_cast<float32>( VoiceChatFormat::kSampleRate );
                frame[index]          = static_cast<int16>( MathUtil::sin( 2.0f * MathUtil::kPi * kToneHertz * seconds ) * kToneAmplitude );
            }
            return frame;
        }
    } // namespace

    /**
     * @struct SeatNetSessionDevEntries
     * @brief `SeatNetSessionComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SeatNetSessionDevEntries final : DevEntryExtension<SeatNetSessionDevEntries, SeatNetSessionComponent>
    {
        REFLECT_BODY();

        /** @brief 마이크 없이 자리 @p speakerSeat 에서 시험음 한 블록을 말하게 합니다(시나리오). 클라이언트는 자기 자리로만 말하고, 그 블록은 마이크와 같은 길로 서버에 갑니다. */
        [[nodiscard]] FUNCTION( DevCommand = "seat.voicetone", Tooltip = "Speak one test tone block from a seat without a microphone" )
        bool feedVoiceTone( float32 speakerSeat )
        {
            const int32        seat      = static_cast<int32>( speakerSeat );
            const bool         bInRange  = 0 <= seat && seat < ReflectedMethod<int32()>::call( getTarget(), "getSeatCount" );
            const bool         bMaySpeak = getTarget().isReplica() == false || seat == getTarget().getLocalSeat(); // 클라이언트는 자기 자리로만 말한다
            const bool         bCanSpeak = bInRange && bMaySpeak;
            GameObjectManager* pManager  = getTarget().findMutableManager();
            if ( bCanSpeak == false || pManager == nullptr )
                return false;
            const vector<int16> listFrame = makeToneFrame( kSeatNetSessionField<ToneSequence>.read( getTarget() ) * VoiceChatFormat::kFrameSamples );
            SeatHeardBody       block;
            block._seat  = seat;
            block._epoch = kToneEpoch;
            if ( kSeatNetSessionField<ToneEncoder>.edit( getTarget() ).encode( listFrame.data(), block._bytes ) == false )
                return false;
            block._sequence = ++kSeatNetSessionField<ToneSequence>.edit( getTarget() );
            if ( getTarget().isReplica() )
                getTarget().submitVoice( block._bytes ); // 순번 · 흐름 번호는 연결이 매긴다
            else
                ReflectedMethod<void( GameObjectManager&, const SeatHeardBody& )>::call( getTarget(), "routeVoice", *pManager, block );
            return true;
        }
    };
} // namespace sw

#include "SeatNetSessionDevEntries.cpp.gen.inl"
