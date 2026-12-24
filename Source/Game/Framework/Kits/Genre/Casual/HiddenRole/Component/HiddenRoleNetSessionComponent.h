/**
 * @file HiddenRoleNetSessionComponent.h
 * @brief 숨은 역할의 여러 사람 플레이입니다. 서버의 디렉터가 판을 돌리고, 접속한 사람은 자리를 받아 명령 · 걸음 · 음성을 보내며 자기에게 가린 판만 받습니다.
 * @details 디렉터(`HiddenRoleGameModeComponent`)와 같은 오브젝트에 둔다. 목소리는 `HiddenRoleRound::computeVoiceGain`(거리 · 벽 · 유령)만큼 들린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HiddenRoleGameModeComponent;

    REFLECT( Category = "HiddenRole", DisplayName = "Hidden Role Net Session", Tooltip = "Server-authoritative multiplayer and proximity voice of a hidden role round" )
    class SW_KIT_API HiddenRoleNetSessionComponent : public SeatNetSessionComponent
    {
    public:
        REFLECT_BODY();

        explicit HiddenRoleNetSessionComponent( GameObject& owner );
        ~HiddenRoleNetSessionComponent() override;

    protected:
        int32   getSeatCount() const override;
        void    updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) override;
        void    writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) override;
        void    updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) override;
        float32 computeVoiceGain( int32 speaker, int32 listener ) const override;
        void    onVoiceReceived( GameObjectManager& manager, int32 speaker ) override;

    private:
        HiddenRoleGameModeComponent* findDirector() const;
    };
} // namespace sw
