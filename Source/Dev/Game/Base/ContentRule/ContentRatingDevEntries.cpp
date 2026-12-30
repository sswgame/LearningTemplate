#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kContentRatingField{};
        template <>
        constexpr PrivateField<&ContentRatingSubsystem::_profileChangedMulticast> kContentRatingField<struct ProfileChangedMulticast>{};
        template <>
        constexpr PrivateField<&ContentRatingSubsystem::_profile> kContentRatingField<struct Profile>{};
        template <>
        constexpr PrivateField<&ContentRatingSubsystem::_loadSubscription> kContentRatingField<struct LoadSubscription>{};
    } // namespace

    /**
     * @struct ContentRatingDevEntries
     * @brief `ContentRatingSubsystem` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ContentRatingDevEntries final : DevEntryExtension<ContentRatingDevEntries, ContentRatingSubsystem>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "ContentRating.Value", Tooltip = "Effective value of rating rule key on this device (-1 when not declared)" )
        int32 readValue( const hashed_string& ruleID ) const { return getTarget().readRule( ruleID ).value_or( ContentAgeProfile::kUnknown ); }
        FUNCTION( Watch = "ContentRating.PlayerAge", Tooltip = "Confirmed age band of this device (-1 unknown)" )
        int32 getPlayerAge() const { return getTarget().getProfile().getPlayerAge(); }
        /** @brief 욕설 음성을 죽이라고 오디오에 보낸 상태인지입니다(`update` 가 정한다). */
        FUNCTION( Watch = "ContentRating.VoiceMuted", Tooltip = "Whether profane voice lines are being muted (audio parameter ContentVoiceMute)" )
        bool isVoiceMuted() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bVoiceMuted" ); }
        /** @brief 기기 기록을 지웁니다. 개발 · 자동화의 되돌리기 전용이며 화면에서는 부르지 않습니다. */
        FUNCTION( DevCommand = "rating.reset", Tooltip = "Clear the age profile of this device (development only)" )
        void resetProfile()
        {
            kContentRatingField<LoadSubscription>.edit( getTarget() ) = Subscription{}; // 아직 안 온 읽기가 지운 기록을 되살리지 않는다
            kContentRatingField<Profile>.edit( getTarget() )          = ContentAgeProfile{};
            ReflectedMethod<void()>::call( getTarget(), "save" );
            ReflectedMethod<void()>::call( getTarget(), "refreshPlayTime" );
            kContentRatingField<ProfileChangedMulticast>.edit( getTarget() ).broadcast();
        }
    };
} // namespace sw

#include "ContentRatingDevEntries.cpp.gen.inl"
