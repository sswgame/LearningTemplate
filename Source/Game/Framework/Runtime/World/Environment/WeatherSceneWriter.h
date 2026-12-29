/**
 * @file WeatherSceneWriter.h
 * @brief 날씨 값을 씬의 빛 · 하늘 · 안개 · 바람 · 소리와 지면 머티리얼 파라미터 묶음에 씁니다 — 흐리면 해가 어둡고, 폭풍이면 풀 · 천 · 돛이 바람을 더 받고, 비가 오면 빗소리가 나고 땅이 젖습니다.
 * @details 머티리얼 쓰개(`WeatherMaterialWriter`)와 같은 자리 · 같은 까닭이다: 날씨는 판 상태(`GameStateComponent`)가 소유하고 Engine 은 날씨를 모르므로(층 방향) 판 상태가 이 쓰개를 들고 틱마다 민다.
 *          무엇을 어떻게 움직이는지는 날씨 카탈로그의 데이터다(`<SceneBinding>` · `<SoundBinding>` · `<ColorKey>`) — 바인딩이 없는 카탈로그는 아무것도 쓰지 않는다.
 *          씬 값은 배율로만 움직인다: 씬에 적은 값 · 시간대(`DaylightComponent`)가 정한 세기 위에 곱하고, 닫을 때 1 로 되돌린다(저장되지 않는다).
 *          소리는 소리 창구(`ISoundPlayer`)로 낸다 — 전용 서버는 창구가 없어 아무것도 내지 않는다. 듣는 자리의 하늘 열림은 주 시점에서 잰다(`WeatherShelter`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class WeatherCatalog;
    class WeatherState;
    struct WeatherColorKey;
    enum class WeatherSceneTarget : uint8;

    /** @class WeatherSceneWriter @brief 판 상태의 날씨를 카탈로그의 바인딩대로 씬 값과 소리에 씁니다(파일 머리말 참고). 게임 스레드, 틱 밖에서만 씁니다. */
    REFLECT( DevReflect )
    class SW_GAME_API WeatherSceneWriter
    {
    public:
        REFLECT_BODY( DevReflect );
        WeatherSceneWriter();

        WeatherSceneWriter( const WeatherSceneWriter& )            = delete;
        WeatherSceneWriter& operator=( const WeatherSceneWriter& ) = delete;

        /** @brief 카탈로그 @p pCatalog 의 바인딩을 씁니다. 카탈로그가 없거나 바인딩이 없으면 열지 않습니다. 쓰던 씬이 있으면 먼저 `close` 를 부릅니다. */
        void open( const WeatherCatalog* pCatalog );
        /** @brief 날씨 @p weather 의 값으로 씬 배율을, 시각 @p hour(0..24)와 날씨로 색조를 쓰고 소리를 내고 멈춥니다. 열리지 않았으면 아무것도 하지 않습니다. */
        void apply( GameObjectManager& manager, const WeatherState& weather, float32 hour );
        /** @brief 씬 배율을 1 로, 색조를 흰색으로 되돌리고 소리를 멈춥니다. 멱등입니다. @p pManager 가 nullptr 이면 씬 값은 두고 소리만 멈춥니다. */
        void close( GameObjectManager* pManager );
        /** @brief 쓸 바인딩이 있는지입니다. */
        bool isOpen() const { return _pCatalog != nullptr; }

        /** @brief 시각 @p hour 와 날씨 @p weather 의 색조입니다 — 이웃한 두 키를 시각으로(자정을 넘어) 섞고, 날씨가 넘어가는 중이면 이전 날씨의 색에서 섞는다. 키가 없으면 흰색 · 1 입니다. */
        static WeatherColorKey computeColor( const WeatherCatalog& catalog, const WeatherState& weather, float32 hour );
        /** @brief 이벤트 @p event 를 지금 내고 있는지입니다(소리 창구가 없어도 낼 차례면 true). */
        bool isSoundPlaying( const hashed_string& event ) const;
        /** @brief 마지막으로 잰 듣는 자리의 하늘 열림(0 실내 .. 1 트임)입니다. 소리를 내는 동안만 잰다. */
        float32 getSkyOpenness() const { return _skyOpenness; }

    private:
        /** @brief 소리 바인딩 하나의 상태입니다. */
        struct SoundState
        {
            SoundPlayingID _playingID{ 0 };  ///< 낸 소리의 번호(창구가 없으면 0)
            float32        _written{ 0.0f }; ///< 지난번에 건 날씨 값 — 바뀔 때만 건다
            uint8          _bPlaying{ 0 };   ///< 날씨 값이 0 보다 커 내는 중이다
        };

        /** @brief 대상 @p target 의 배율 @p scale 을 씬의 컴포넌트에 씁니다. */
        static void writeScale( GameObjectManager& manager, WeatherSceneTarget target, float32 scale );
        /** @brief 색조 @p color 를 씬의 안개 · 하늘 · 후처리 볼륨에 씁니다. */
        static void writeColor( GameObjectManager& manager, const WeatherColorKey& color );
        /** @brief 소리 바인딩마다 내기 · 멈추기 · 파라미터를 맞춥니다. */
        void updateAudio( GameObjectManager& manager, const WeatherState& weather );
        /** @brief 날씨 @p weather 에서 대상 @p target 의 배율입니다 — 그 대상의 바인딩을 모두 곱한 것(없으면 1)입니다. */
        FUNCTION( TestCallable )
        static float32 computeScale( const WeatherCatalog& catalog, const WeatherState& weather, WeatherSceneTarget target );

    private:
        const WeatherCatalog* _pCatalog;       ///< 연 카탈로그(판 상태가 쥔 판 — 판 상태가 이 쓰개보다 오래 산다)
        vector<SoundState>    _listSoundState; ///< 소리 바인딩과 길이가 같다
        float32               _skyOpenness;
        uint8                 _boundTargetMask; ///< 바인딩이 있는 대상의 비트 — 없는 대상은 쓰지 않는다(다른 코드가 쓴 배율을 덮지 않게)
        uint8                 _bHasColorKey;    ///< 카탈로그에 색조 키가 있다 — 없으면 색조를 쓰지 않는다
    };

    class MaterialParameterCollection;
    struct WeatherMaterialBinding;

    /**
     * @class WeatherMaterialWriter
     * @brief 판 상태의 날씨를 카탈로그의 바인딩대로 머티리얼 파라미터 묶음에 씁니다 — 비가 오면 땅이 젖고 웅덩이가 차고 빗방울 링이 돕니다.
     * @details 날씨(`WeatherState` — GameFramework)는 판 상태(`GameStateComponent`)가 소유하고, 지면 머티리얼(Engine)은 파라미터 묶음(`engine/materials/nature/weather.matparams.xml` 의
     *          Weather · Rain)을 읽는다. Engine 은 날씨를 읽을 수 없어(층 방향) 판 상태가 이 쓰개를 들고 틱마다 민다 — 장면마다 컴포넌트를 놓지 않는다. 날씨를 연 판 상태면
     *          (디렉터 컴포넌트든 키트 게임 모드든) 늘 이어진다. 어느 칸에 어느 날씨 값을 쓰는지는 날씨 카탈로그의 데이터다(`WeatherCatalog::getMaterialBindings` —
     *          언리얼에서 날씨 에셋이 자기 MPC 와 칸을 정하는 방식). 바인딩이 없는 카탈로그(강수가 없는 날씨)는 아무것도 쓰지 않는다.
     *          날씨가 낸 값이 지난번에 쓴 값과 다를 때만 쓴다 — 날씨가 그대로인 동안 개발 명령(`matparam`)으로 바꾼 값은 날씨가 움직일 때까지 남는다.
     *          묶음은 프로세스에 한 벌이라(에셋 캐시) 닫을 때 쓴 칸을 연 때의 값으로 되돌린다 — 다음 씬 · 다음 시나리오가 비 온 땅을 물려받지 않는다.
     *          열기 · 쓰기 · 닫기는 게임 스레드에서 한다(묶음은 게임 스레드만 고친다 — `MaterialParameterCollection`).
     */
    REFLECT( DevReflect )
    class SW_GAME_API WeatherMaterialWriter
    {
    public:
        REFLECT_BODY( DevReflect );
        WeatherMaterialWriter();
        ~WeatherMaterialWriter();

        WeatherMaterialWriter( const WeatherMaterialWriter& )            = delete;
        WeatherMaterialWriter& operator=( const WeatherMaterialWriter& ) = delete;

        /**
         * @brief 카탈로그 @p pCatalog 의 묶음을 받고 쓸 칸의 지금 값을 적어 둡니다. 열려 있으면 먼저 닫습니다. 카탈로그가 없거나 바인딩이 없으면 열지 않습니다.
         * @details 묶음을 읽지 못하면 받기가 오류를 남기고, 묶음에 없는 칸은 오류를 남기고 그 칸만 쓰지 않는다.
         */
        void open( const WeatherCatalog* pCatalog );
        /** @brief 날씨 @p weather 의 값으로 바뀐 칸을 씁니다. 열리지 않았으면 아무것도 하지 않습니다. */
        void apply( const WeatherState& weather );
        /** @brief 쓴 칸을 연 때의 값으로 되돌리고 묶음을 놓습니다. 멱등입니다. */
        void close();
        /** @brief 쓸 묶음을 쥐고 있는지입니다. */
        bool isOpen() const { return _pCollection != nullptr; }

    private:
        /** @brief 칸 @p binding 의 새 값입니다 — 이름이 적힌 채널은 날씨 @p pWeather 의 그 값(날씨가 없으면 0)이고 빈 채널은 @p fileValue 의 그 채널입니다. */
        FUNCTION( TestCallable )
        static float4 computeValue( const WeatherMaterialBinding& binding, const float4& fileValue, const WeatherState* pWeather );

    private:
        /** @brief 머티리얼 바인딩 하나의 상태입니다. */
        struct SlotState
        {
            float4 _startValue{};         ///< 연 때의 칸 값(빈 채널 · 되돌리기)
            float4 _written{};            ///< 지난번에 쓴 값(바뀔 때만 쓴다)
            bool   _bUsable{ false };     ///< 묶음에 있는 칸이다
            bool   _bHasWritten{ false }; ///< 한 번이라도 썼다
        };

    private:
        const WeatherCatalog*                   _pCatalog;      ///< 연 카탈로그(판 상태가 쥔 판 — 판 상태가 이 쓰개보다 오래 산다)
        shared_ptr<MaterialParameterCollection> _pCollection;   ///< 쓰는 묶음(열지 않았으면 nullptr)
        vector<SlotState>                       _listSlotState; ///< 머티리얼 바인딩과 길이가 같다
    };
} // namespace sw
