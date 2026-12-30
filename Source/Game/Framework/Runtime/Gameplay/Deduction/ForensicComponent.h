/**
 * @file ForensicComponent.h
 * @brief 감식 미니게임(지문 · 혈흔 반응 · 음성 · 영상 분석)입니다.
 * @details 네 가지가 같은 규칙이다: 격자에 숨은 흔적을 도구로 드러내고(가루 · 시약 · 구간 듣기 · 프레임 넘기기), 정한 몫을 넘으면 후보와 대조한다.
 *          음성 · 영상은 높이 1 인 격자(시간 축)다. 다 풀면 같은 오브젝트의 `DialogueRunnerComponent` 법정 기록에 결과를 더한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ClueBoard.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 감식 종류입니다(도구 이름만 다르고 규칙은 같다). */
    ENUM()
    enum class ForensicType : uint8
    {
        Prints     ENUMERATOR( DisplayName = "Prints" ) = 0, ///< 지문 채취
        Bloodstain ENUMERATOR( DisplayName = "Bloodstain" ),
        Voice      ENUMERATOR( DisplayName = "Voice" ),
        Video      ENUMERATOR( DisplayName = "Video" ),
    };

    /** @brief 감식 하나입니다. */
    REFLECT()
    struct SW_GAME_API ForensicTest
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Test id" )
        hashed_string _id{};
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Display name or localization key" )
        string _name;
        PROPERTY( Tooltip = "Prints, Bloodstain, Voice or Video" )
        ForensicType _type{ ForensicType::Prints };
        PROPERTY( Min = 1, Tooltip = "Grid width (time steps for voice and video)" )
        int32 _width{ 1 };
        PROPERTY( Min = 1, Tooltip = "Grid height (1 for voice and video)" )
        int32 _height{ 1 };
        PROPERTY( Min = 0, Tooltip = "Cells around the touched one that the tool also reaches" )
        int32 _radius{ 0 };
        PROPERTY( Tooltip = "Cells (y * width + x) that hold a trace" )
        vector<int32> _listTarget;
        PROPERTY( Min = 0, Max = 1, Tooltip = "Share of the traces that has to show" )
        float32 _requiredShare{ 1.0f };
        PROPERTY( Min = 0, Tooltip = "Tool uses allowed before the test starts over (0: no limit)" )
        int32 _tries{ 0 };
        PROPERTY( Tooltip = "Candidates to match the trace against (empty: showing the trace solves it)" )
        vector<hashed_string> _listCandidate;
        PROPERTY( Tooltip = "Matching candidate" )
        hashed_string _answer{};
        PROPERTY( Required, Tooltip = "Evidence of the dialogue graph that the result adds or updates" )
        hashed_string _evidence{};
        PROPERTY( Min = 0, Tooltip = "Description revision the result gives" )
        int32 _revision{ 0 };

        /** @brief (@p x, @p y)에 도구를 대면 드러나는 흔적 칸을 @p inoutListRevealed 에 더합니다. 격자 밖이면 false 입니다. */
        [[nodiscard]] bool reveal( int32 x, int32 y, vector<int32>& inoutListRevealed ) const;
        /** @brief 드러난 흔적이 필요한 몫 이상인지입니다. 흔적이 없는 감식은 false 입니다. */
        bool isShown( const vector<int32>& listRevealed ) const;
    };

    /** @brief 감식 진행(지금 감식 · 드러난 흔적 · 푼 감식)을 갖는 컴포넌트입니다. */
    REFLECT( Category = "Gameplay", DisplayName = "Forensics", Tooltip = "Fingerprint, bloodstain, voice and video minigames" )
    class SW_GAME_API ForensicComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ForensicComponent );
        static constexpr bool kStateBytesRoot = true;

        PROPERTY( Category = "Forensics", Tooltip = "Tests of this case" )
        vector<ForensicTest> _listTest{};

        explicit ForensicComponent( GameObject& owner );
        ~ForensicComponent() override = default;

        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

        /** @brief 감식을 시작합니다. 이미 푼 감식은 false 입니다. */
        FUNCTION( DevCommand = "forensic.begin", Tooltip = "Start a forensic test" )
        bool begin( string_view testID );
        /** @brief 지금 감식의 (@p x, @p y)에 도구를 댑니다. 횟수를 다 쓰면 처음부터입니다. */
        FUNCTION( DevCommand = "forensic.apply", Tooltip = "Use the tool on a cell" )
        bool apply( int32 x, int32 y );
        /** @brief 드러난 흔적을 후보와 대조합니다. 맞으면 감식이 끝납니다. */
        FUNCTION( DevCommand = "forensic.match", Tooltip = "Match the trace against a candidate" )
        bool match( string_view candidateID );

        const ForensicTest*  findActive() const;
        const vector<int32>& getRevealed() const { return _listRevealed; }
        FUNCTION( Watch = "Forensic.Shown", Tooltip = "Traces shown in the current test" )
        uint32 countShown() const { return static_cast<uint32>( _listRevealed.size() ); }
        FUNCTION( Watch = "Forensic.Uses", Tooltip = "Tool uses in the current test" )
        int32 getUses() const { return _uses; }
        FUNCTION( Watch = "Forensic.Solved", Tooltip = "1 when the test given as key is solved" )
        bool isSolved( const hashed_string& testID ) const { return _solved.hasClue( testID ); }

    private:
        /** @brief 결과를 법정 기록에 더하고 감식을 닫습니다. 러너가 없거나 그래프에 그 증거가 없으면 false 입니다. */
        [[nodiscard]] bool solve( const ForensicTest& test );
        void               restart();

    private:
        PROPERTY( RuntimeState )
        hashed_string _activeTest{};
        PROPERTY( RuntimeState )
        vector<int32> _listRevealed{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _uses{ 0 };
        PROPERTY( RuntimeState )
        ClueBoard _solved{}; ///< 푼 감식 id
    };
} // namespace sw
