/**
 * @file VoiceLogComponent.h
 * @brief 게임 안 단말 · 음성 기록입니다(둠 3). 상호작용하면 녹음을 내고 받아 적은 줄을 자막으로 올립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AudioPlayableAsset;

    /**
     * @class VoiceLogComponent
     * @brief 같은 오브젝트의 `InteractableComponent` 가 끝나면 `play` 합니다. 다시 들으면 앞서 올린 줄을 내리고 처음부터 올립니다.
     */
    REFLECT( Category = "Dialogue", DisplayName = "Voice Log", Tooltip = "Terminal or audio diary: plays a recording and shows its lines when used" )
    class SW_GAME_API VoiceLogComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit VoiceLogComponent( GameObject& owner );
        ~VoiceLogComponent() override = default;

        void onBeginPlay() override;

        /** @brief 녹음과 줄을 냅니다. 게임 스레드, 틱 밖. */
        FUNCTION( DevCommand = "voicelog.play", Tooltip = "Play the voice log" )
        void play();
        FUNCTION( Watch = "VoiceLog.PlayCount", Tooltip = "How many times the target log was played" )
        uint32 getPlayCount() const { return _playCount; }

    private:
        void handleUsed( const GameObject& user );

    private:
        PROPERTY( Category = "Voice Log", DisplayName = "Speaker", Tooltip = "Localization key or plain text", Meta = "Localizable" )
        string _speaker{};
        PROPERTY( Category = "Voice Log", DisplayName = "Lines", Tooltip = "Localization keys or plain text, shown in order", Meta = "Localizable" )
        vector<string> _listLine{};
        PROPERTY( Category = "Voice Log", DisplayName = "Recording" )
        AssetRef<AudioPlayableAsset> _voice{};
        PROPERTY( RuntimeState, Category = "Voice Log", DisplayName = "Play Count", Tooltip = "Runtime" )
        uint32 _playCount{ 0 };
        PROPERTY( Transient )
        vector<uint32> _listPostedLine; ///< 자막 창구가 준 id — 실행 중에만 뜻이 있다
        Subscription   _usedSubscription;
    };
} // namespace sw
