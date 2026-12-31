/**
 * @file ControlIntentHistory.h
 * @brief 의도 기록을 정의합니다.
 * @details 폰마다 틱별 `ControlIntent` 고리를 둔다. 게임플레이 리플레이, 킬캠, 버그 재현이 행동 층을 이 기록에 적는다. 파일은 `.swreplay` 의 `Intent` 덩이다(`ReplayRecorder`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class PawnComponent;
    class ReplayFile;

    /**
     * @brief 의도 트랙의 종류입니다. 파일의 트랙 머리에 번호로 적히므로 순서를 바꾸면 옛 기록은 읽히지 않는다.
     * @details 종류는 이름과 따로 싣는다. 이름 모양(접두사 · 예약 이름)으로 가르면 그 이름을 가진 폰이 재생에서 빠지거나 명령 트랙과 섞였다.
     */
    ENUM()
    enum class ControlIntentTrackType : uint8
    {
        Pawn,          ///< 폰 하나의 의도. 재생은 같은 이름의 폰에 건다
        GameModeInput, ///< 게임 모드 뷰의 디렉터 입력(`GameModeInput`). 뷰가 이름으로 찾아 읽는다
        Command,       ///< UI 가 낸 게임 상태 명령 바이트(`ControlSystem::acceptCommand`). 기록에 하나뿐이다
        Count,
    };

    /**
     * @class ControlIntentHistory
     * @brief 폰마다 틱 고리 하나를 둡니다. 조종 시스템이 켜진 동안(`ControlSystem::setRecording`) 틱마다 모든 폰의 의도를 넣습니다.
     * @details 파일은 `.swreplay` 의 `Intent` 덩이다. 쓰기는 `ReplayRecorder`(틱마다 덩이 하나), 읽기는 `readChunks` 다.
     *          의도 트랙만 읽으면 시작 상태(씬과 난수 씨앗)가 없다. 같은 씬을 처음부터 같은 고정 프레임 시간으로 재생할 때만 같은 궤적이 나온다.
     *          자동화 시나리오의 `fixedDelta` 와 같은 조건이다.
     *          이름이 같은 폰이 둘이면 재생은 앞의 것을 찾으므로, 기록할 폰은 이름을 다르게 둔다.
     *          언리얼의 `FSavedMove` 목록과 유니티 Netcode 의 `ICommandData` 버퍼에 해당하며, 입력 층 녹화(`ReplayRawInputTrack`)와 달리 키 바인딩과 무관하다.
     *          게임 스레드에서만 써야 한다(에셋은 공유 캐시가 워커에서 새 객체에 읽어 내준다).
     */
    REFLECT( DevReflect )
    class SW_GAME_API ControlIntentHistory
    {
        friend struct AssetTypeLoader;

    public:
        /** @struct Track @brief 트랙 하나의 기록입니다. 틱 [_firstTick, _lastTick] 이 고리에 들어 있으며, 고리가 돌면 오래된 틱부터 잊습니다. */
        struct Track
        {
            KeyedRingBuffer<ControlIntent>  _ring{};
            hashed_string                   _pawnName{}; ///< 트랙 이름. 폰 트랙이면 폰 오브젝트 이름이고 재생은 이 이름으로 폰을 찾는다
            TComponentHandle<PawnComponent> _pawn{};     ///< 기록한 폰(폰 트랙이 아니거나 읽은 기록이면 무효)
            uint32                          _firstTick{ 0 };
            uint32                          _lastTick{ 0 };
            ControlIntentTrackType          _type{ ControlIntentTrackType::Pawn };
        };

        REFLECT_BODY( DevReflect );
        static constexpr int32 kDefaultCapacityTicks = 3600; ///< 폰마다 기본 링 버퍼 크기. 60 Hz 로 1 분이다
        static constexpr int32 kMaxTrackCount        = 4096; ///< 파일 하나의 폰 수 상한(깨진 덩이를 큰 할당으로 읽지 않게)
        static constexpr int32 kMaxNameBytes         = 256;  ///< 폰 이름 바이트 상한
        /** @brief 명령 트랙(`ControlIntentTrackType::Command`)의 표시 이름입니다. 트랙은 종류로 찾고 이 이름으로 가르지 않는다. */
        static constexpr string_view kCommandTrackName = "Commands";
        /** @brief 기록 파일의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".swreplay", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `ControlIntentHistory.cpp` 의 공유 캐시 줄). 씬 데이터의 `AssetRef<ControlIntentHistory>` 를 미리 읽기가 붙든다. */
        static constexpr AssetTypeDesc kAssetType{ "ControlIntentHistory", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        ControlIntentHistory();

        /** @brief 폰마다 @p capacityTicks 틱을 들 고리로 비웁니다. 1 보다 작으면 1 로 봅니다. */
        void initialize( int32 capacityTicks );

        /** @brief @p pawn 의 @p tick 의도를 넣습니다. 처음 보는 폰이면 트랙을 엽니다. 틱은 폰마다 하나씩 늘어야 하며, 건너뛰면 그 틱부터 다시 시작합니다. */
        void record( uint32 tick, const TComponentHandle<PawnComponent>& pawn, const hashed_string& pawnName, const ControlIntent& intent );
        /** @brief 폰이 아닌 트랙(@p type 는 `Pawn` 이 아니다)에 @p tick 의 의도를 넣습니다. 종류와 이름으로 트랙을 찾고, 틱 규칙은 폰 판과 같습니다. */
        void record( uint32 tick, ControlIntentTrackType type, const hashed_string& trackName, const ControlIntent& intent );

        /**
         * @brief @p file 의 `Intent` 덩이(`ReplayRecorder::recordIntents`)를 틱 순서로 읽어 이 기록을 바꿉니다. 다른 트랙은 건너뜁니다.
         * @details 폰마다 틱이 이어지지 않으면 그 틱부터 다시 쌓는다(`record` 와 같은 규칙). 고리는 트랙 길이만큼 잡는다.
         * @return 덩이가 깨졌으면(폰 수 · 이름 · 폰 번호 · 의도) 이유를 반환하고 기록은 부르기 전 그대로입니다. @p label 은 오류 글의 출처입니다.
         */
        [[nodiscard]] expected<void> readChunks( const ReplayFile& file, string_view label );
        /**
         * @brief 읽은 `.swreplay` 바이트 @p bytes 의 의도 트랙으로 이 기록을 바꿉니다. 못 읽으면 이유를 반환합니다. @p label 은 오류 글의 출처입니다.
         * @details 빌드 id 를 대조하지 않는다(`ReplayFile::read` 에 `nullopt`). 의도 트랙만 다른 폰에 틀어 주는 쪽(개발 명령 · 기록 조종자 에셋)은 검증하는 재생이 아니고,
         *          에셋은 빌드마다 다시 녹화할 수 없다. 같은 궤적을 검증하는 전체 재생은 `ReplayFile::read` 로 빌드를 대조한다.
         */
        [[nodiscard]] expected<void> loadFromBytes( const vector<uint8>& bytes, string_view label );

        int32 getTrackCount() const { return static_cast<int32>( _listTrack.size() ); }
        /** @brief 트랙 하나를 반환합니다. @p trackIndex 는 0 부터 `getTrackCount` 미만입니다. */
        const Track& getTrack( int32 trackIndex ) const { return _listTrack[static_cast<size_t>( trackIndex )]; }
        /** @brief 종류가 @p type 이고 이름이 @p name 인 트랙의 인덱스를 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findTrack( ControlIntentTrackType type, const hashed_string& name ) const;
        /** @brief 그 틱의 의도를 반환합니다. 범위 밖이거나 고리가 덮었으면 nullptr 입니다. */
        const ControlIntent* findIntent( int32 trackIndex, uint32 tick ) const;
        /** @brief 트랙의 남은 틱을 처음부터 순서대로 @p outListIntent 에 담습니다. 먼저 비우며, 빈 틱이 있으면 false 입니다. */
        [[nodiscard]] bool copyTrack( int32 trackIndex, vector<ControlIntent>& outListIntent ) const;

        /** @brief 고리에 남아 있는 가장 이른 틱을 반환합니다. */
        static uint32 computeOldestTick( const Track& track );

    private:
        /**
         * @brief 에셋 @p assetID(씬 데이터의 트랙 칸 - 낱개 파일 또는 팩)의 의도 트랙을 읽습니다. 규칙은 `loadFromBytes` 와 같습니다. 읽지 못하면 까닭을 남기고 false 입니다. 종류의 로더(공유 캐시)만 부른다.
         * @details 런타임 입구는 에셋뿐이다. 디스크 녹화 파일은 개발 경로가 쓰고(시나리오 `<ReplayStopRecording>` · 명령줄 `-replayRecord`) 읽는다(`intent.play` 가 `loadFromBytes` 로, GameFrameworkDev).
         *          언리얼 데모 녹화(`demorec`)가 개발 도구인 것과 같은 자리이고, 플레이어 데이터가 아니라 로컬 저장 슬롯에 두지 않는다.
         */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 트랙 @p trackIndex 에 @p tick 의도를 잇거나(다음 틱) 그 틱부터 다시 쌓습니다. */
        void appendTick( int32 trackIndex, uint32 tick, const ControlIntent& intent );
        /** @brief 기록을 모두 비웁니다. 고리 크기는 그대로입니다. */
        void reset();

    private:
        vector<Track>                _listTrack;
        unordered_map<uint64, int32> _mapComponentIDToTrack; ///< 기록한 폰의 컴포넌트 id 에서 트랙 인덱스로 가는 맵
        PROPERTY( NoSave )
        int32 _capacityTicks;
    };

    /** @brief 공유 캐시는 `ControlIntentHistory.cpp` 가 인스턴스화합니다. 쓰는 쪽은 `AssetRef<ControlIntentHistory>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ControlIntentHistory );
} // namespace sw
