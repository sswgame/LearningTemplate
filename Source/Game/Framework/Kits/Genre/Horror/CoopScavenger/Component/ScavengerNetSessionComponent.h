/**
 * @file ScavengerNetSessionComponent.h
 * @brief 협동 수집 공포의 여러 사람 플레이와 음성입니다. 서버의 디렉터가 원정을 돌리고, 접속한 사람은 승무원 자리를 받아 명령 · 음성을 보냅니다.
 * @details 디렉터(`ScavengerGameModeComponent`)와 같은 오브젝트에 둔다. 말은 같은 곳 · 이웃한 곳까지 들리고(잠긴 문은 막는다), 무전기가 우주선에 있으면 어디서든 들린다.
 *          죽은 승무원의 말은 죽은 사람만 듣는다(리썰 컴퍼니).
 *          shortcut: 상태는 디렉터 상태 바이트를 통째로 보낸다(상한 `SeatSessionMessage::kMaxStateBytes`, 넘으면 서버가 오류를 남긴다). 월드 상태의 시계 · 날씨와
 *          클라이언트의 HUD · 말소리 밖의 효과음은 옮기지 않는다, 여러 사람 판을 콘텐츠로 열 때 복제 레이아웃으로 나눈다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScavengerGameModeComponent;

    REFLECT( Category = "CoopScavenger", DisplayName = "Scavenger Net Session", Tooltip = "Server-authoritative multiplayer with proximity voice and walkie-talkie of a coop scavenger expedition" )
    class SW_KIT_API ScavengerNetSessionComponent : public SeatNetSessionComponent
    {
    public:
        REFLECT_BODY();

        explicit ScavengerNetSessionComponent( GameObject& owner );
        ~ScavengerNetSessionComponent() override;

    protected:
        int32   getSeatCount() const override;
        void    updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) override;
        void    writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) override;
        void    updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) override;
        float32 computeVoiceGain( int32 speaker, int32 listener ) const override;

    private:
        friend struct ScavengerNetSessionComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        ScavengerGameModeComponent* findDirector() const;
        /**
         * @brief 말이 들리는 세기([0, 1])입니다.
         * @param areaSteps 말한 이의 곳에서 듣는 이의 곳까지의 걸음 수입니다. 길이 없으면 음수입니다.
         * @param neighborGain 이웃한 곳(한 걸음)에서 들리는 세기입니다.
         */
        static float32 computeTalkGain( bool bSpeakerDead, bool bListenerDead, bool bRadio, int32 areaSteps, float32 neighborGain );

    private:
        PROPERTY( Category = "Voice", DisplayName = "Neighbor Voice Gain", Tooltip = "Loudness of talk heard one area away without a walkie-talkie", Min = 0.0, Max = 1.0 )
        float32 _neighborVoiceGain{ 0.5f };
        PROPERTY( Transient )
        float2 _pendingFace{}; ///< 클라이언트: 서버의 상태에 아직 안 나타난 돌아볼 쪽
    };
} // namespace sw
