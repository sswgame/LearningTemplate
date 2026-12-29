/**
 * @file WalkAndTalkComponent.h
 * @brief 컷 없이 NPC 가 걸으며 말하는 연출입니다(하프라이프). 스플라인을 따라 걷고, 듣는 이가 뒤처지면 서서 기다립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SplinePath;

    /**
     * @class WalkAndTalkComponent
     * @brief `_path` 오브젝트의 `SplineComponent` 를 따라 자기 오브젝트를 옮기며, `_lineSpacing` 마다 다음 줄을 자막으로 올립니다.
     * @details 게임플레이 조작을 빼앗지 않는다. 듣는 이(`_listener`)가 `_waitDistance` 보다 멀면 걷지 않는다(비우면 기다리지 않는다).
     */
    REFLECT( Category = "Dialogue", DisplayName = "Walk And Talk", Tooltip = "Walks a spline while speaking and waits for the listener" )
    class SW_GAME_API WalkAndTalkComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit WalkAndTalkComponent( GameObject& owner );
        ~WalkAndTalkComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 길 끝에 닿았으면 true 입니다. 길(`_path` 의 스플라인)이 없으면 false 입니다. 미행 · 호위처럼 걷는 이의 도착을 기다리는 규칙이 읽습니다. */
        bool hasArrived() const;
        /** @brief 길의 처음으로 되돌립니다(줄도 처음부터). 다음 틱이 그 자리에 세웁니다. */
        void restart();

    private:
        friend struct WalkAndTalkComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 걷고 줄을 올립니다(게임 스레드, 틱 밖). */
        void step();
        /** @brief `_path` 오브젝트의 굳힌 월드 곡선입니다. 오브젝트 · 스플라인이 없거나 곡선이 비었으면 nullptr 입니다. 지금 호출 안에서만 씁니다. */
        const SplinePath* findWorldPath() const;
        /** @brief 한 걸음 뒤의 이동 거리입니다. 듣는 이가 @p waitDistance(0 이면 늘 걷는다)보다 멀면 그대로고, @p length 를 넘지 않습니다. */
        static float32 computeNextDistance( float32 distance, float32 speed, float32 stepSeconds, float32 listenerDistance, float32 waitDistance, float32 length );

    private:
        PROPERTY( Category = "Walk And Talk", DisplayName = "Path" )
        GameObjectHandle _path{};
        PROPERTY( Category = "Walk And Talk", DisplayName = "Listener" )
        GameObjectHandle _listener{};
        PROPERTY( Category = "Walk And Talk", DisplayName = "Speed", Min = 0.0, Units = "m/s" )
        float32 _speed{ 1.5f };
        PROPERTY( Category = "Walk And Talk", DisplayName = "Wait Distance", Min = 0.0, Units = m )
        float32 _waitDistance{ 4.0f };
        PROPERTY( Category = "Walk And Talk", DisplayName = "Line Spacing", Min = 0.1, Units = m )
        float32 _lineSpacing{ 3.0f };
        PROPERTY( Category = "Walk And Talk", DisplayName = "Speaker", Tooltip = "Localization key or plain text", Meta = "Localizable" )
        string _speaker{};
        PROPERTY( Category = "Walk And Talk", DisplayName = "Lines", Tooltip = "Localization keys or plain text, shown in order", Meta = "Localizable" )
        vector<string> _listLine{};
        PROPERTY( RuntimeState, Category = "Walk And Talk", DisplayName = "Distance", Watch = "WalkTalk.Distance", Tooltip = "Runtime", Units = m )
        float32 _distance{ 0.0f };
        PROPERTY( RuntimeState, Category = "Walk And Talk", DisplayName = "Next Line", Watch = "WalkTalk.LineCount", Tooltip = "Runtime, lines spoken so far" )
        uint32 _nextLine{ 0 };
        PROPERTY( NoSave )
        float32 _stepSeconds; ///< 이번 틱의 걸음(틱 뒤 `step` 이 읽는다)
    };
} // namespace sw
