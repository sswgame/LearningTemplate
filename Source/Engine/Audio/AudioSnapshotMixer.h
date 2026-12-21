/**
 * @file AudioSnapshotMixer.h
 * @brief 믹스 스냅샷(버스 볼륨 오프셋 · 센드 · 이펙트 파라미터의 세기 블렌드)과 버스 사용자 상태(볼륨 · 음소거 · 솔로)를 그래프에 거는 믹서 상태를 선언합니다.
 * @details `AudioEngine` 이 하나를 들고 오디오 스레드에서만 만진다. 그래프(`AudioMixer`)를 바꿔도 이름으로 남는 상태라 그래프 밖에 둔다.
 *          FMOD Studio 의 스냅샷 · 버스 페이더, 언리얼 Sound Mix(`USoundMix` 의 페이드 인 · 아웃과 클래스 조정)와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    struct AudioSnapshotDef;

    class AudioEffect;
    class AudioMixer;
} // namespace sw

namespace sw
{
    /**
     * @class AudioSnapshotMixer
     * @brief 켜 둔 스냅샷의 세기와 버스 이름별 사용자 상태를 들고, 블록마다 그래프에 적용합니다.
     */
    class SW_API AudioSnapshotMixer
    {
    public:
        /** @brief 켠 스냅샷과 풀어 둔 센드 · 이펙트 슬롯을 모두 지웁니다(엔진 종료 — 슬롯의 이펙트 포인터는 그래프와 함께 사라진다). 버스 사용자 상태는 설정 메뉴의 값이라 남깁니다. */
        void clearSnapshots()
        {
            _listSnapshot.clear();
            _listSendSlot.clear();
            _listEffectSlot.clear();
            _listBusVolumeIndex.clear();
            _listBusVolumeStart.clear();
            _bSlotsResolved = false;
            _bDirty         = true;
        }

        /** @brief 스냅샷을 켭니다. `_fadeIn` 동안 세기를 1 로 올리고, 가장 나중에 켠 것이 마지막에 적용되도록 목록 끝으로 옮깁니다. 그래프에 없는 이름이면 오류를 남깁니다. */
        void startSnapshot( const AudioMixer& mixer, const hashed_string& name );
        /** @brief 스냅샷을 끕니다. `_fadeOut` 동안 세기를 0 으로 내립니다. */
        void stopSnapshot( const hashed_string& name );
        /** @brief 스냅샷 세기를 직접 정합니다(페이드 없음, 게임이 세기를 끌고 간다). 그래프에 없는 이름이면 오류를 남깁니다. */
        void setSnapshotIntensity( const AudioMixer& mixer, const hashed_string& name, float32 intensity );
        /** @brief 스냅샷의 현재 세기입니다. 켜져 있지 않으면 0 입니다. */
        float32 getSnapshotIntensity( const hashed_string& name ) const;

        /** @brief 버스의 사용자 볼륨(선형, [0, 1])을 정하고 그래프에 적용합니다. */
        void setBusUserVolume( AudioMixer& mixer, const hashed_string& bus, float32 volume );
        void setBusMuted( AudioMixer& mixer, const hashed_string& bus, bool bMuted );
        void setBusSolo( AudioMixer& mixer, const hashed_string& bus, bool bSolo );
        /** @brief 버스 사용자 상태를 모두 기본값(볼륨 1 · 음소거 · 솔로 없음)으로 그래프에 다시 걸고 지웁니다. 남는 것은 그래프 데이터의 음소거 · 솔로뿐이다. */
        void resetBusUserState( AudioMixer& mixer );

        /** @brief 새 그래프로 바뀐 뒤 부릅니다. 버스 사용자 상태를 다시 적용하고, 스냅샷 설명자를 이름으로 다시 찾습니다(없어진 이름은 지운다). */
        void applyMixer( AudioMixer& mixer );
        /**
         * @brief 그래프가 처음 들어올 때(`AudioEngine::initialize`) 부릅니다. 스냅샷 설명자마다 버스 볼륨 · 센드 · 이펙트 파라미터가 가리키는 것을 그래프 번호 · 포인터로 풉니다(`applyMixer` 도 부른다).
         * @details `update` 는 이 표만 쓴다. 풀기 전에 `update` 가 불리면 그 자리에서 한 번 풀므로 빠뜨려도 조용히 멈추지 않는다. 할당은 여기서만 일어난다(블록 경로에서는 없다).
         */
        void resolveSlots( const AudioMixer& mixer );
        /** @brief 블록 하나만큼 스냅샷 세기를 옮기고, 버스 오프셋 · 센드 · 이펙트 파라미터에 적용합니다. */
        void update( AudioMixer& mixer );

    private:
        /** @brief 스냅샷 하나의 실행 상태입니다. 켠 순서대로 목록에 둡니다. */
        struct SnapshotState
        {
            hashed_string           _name{};
            const AudioSnapshotDef* _pDesc{ nullptr };
            uint32                  _defIndex{ 0 }; ///< `_pDesc` 의 그래프 데이터 안 번호다(`_listBusVolumeStart` 를 읽는 열쇠).
            float32                 _intensity{ 0.0f };
            float32                 _target{ 0.0f };
            bool                    _bDriven{ false }; ///< 게임이 세기를 직접 정한다.
        };

        /** @brief 스냅샷이 건드리는 센드 하나를 그래프 번호로 풀어 둔 것입니다(`applyMixer` 가 만든다). `update` 가 블록마다 이름을 다시 찾지 않게 한다. */
        struct SendSlot
        {
            hashed_string _bus{};
            hashed_string _target{};
            uint32        _busIndex{ 0 };
            uint32        _targetIndex{ 0 };
            float32       _baseDb{ 0.0f }; ///< 데이터에 적힌 레벨. 스냅샷이 모두 빠지면 이 값으로 돌아온다.
        };

        /** @brief 스냅샷이 건드리는 이펙트 파라미터 하나를 풀어 둔 것입니다. 이펙트 포인터는 그래프가 바뀌면 `applyMixer` 가 다시 만든다. */
        struct EffectSlot
        {
            hashed_string _bus{};
            hashed_string _effect{};
            hashed_string _parameter{};
            AudioEffect*  _pEffect{ nullptr };
            uint32        _parameterIndex{ 0 };
            float32       _baseValue{ 0.0f };
            bool          _bLogarithmic{ false };
        };

        /** @brief 버스 이름에 남는 사용자 상태입니다. 그래프를 바꾸면 다시 적용합니다. */
        struct BusUserState
        {
            hashed_string _bus{};
            float32       _volume{ 1.0f };
            bool          _bMuted{ SW_FALSE };
            bool          _bSolo{ false };
        };

        /** @brief 이름에 해당하는 스냅샷 슬롯을 반환합니다. 없으면 만들고, 그래프에 없는 이름이면 nullptr 를 반환합니다. */
        SnapshotState* getOrCreateSnapshot( const AudioMixer& mixer, const hashed_string& name );
        /** @brief 이름에 해당하는 사용자 상태 슬롯을 반환합니다. 없으면 만듭니다. */
        BusUserState& getOrCreateBusUserState( const hashed_string& bus );
        /** @brief 사용자 상태(볼륨, 음소거, 솔로)를 그래프에 적용합니다. 그래프에 없는 버스면 그대로 둡니다. */
        static void applyBusUserState( AudioMixer& mixer, const BusUserState& state );

    private:
        vector<SnapshotState>    _listSnapshot;       /**< 켜 둔 스냅샷입니다. 켠 순서대로 둡니다. */
        vector<BusUserState>     _listBusUserState;   /**< 버스 이름의 사용자 상태입니다. */
        vector<SendSlot>         _listSendSlot;       /**< 그래프 데이터의 모든 스냅샷이 건드리는 센드입니다. */
        vector<EffectSlot>       _listEffectSlot;     /**< 그래프 데이터의 모든 스냅샷이 건드리는 이펙트 파라미터입니다. */
        vector<optional<uint32>> _listBusVolumeIndex; /**< 스냅샷 설명자마다 `_listBusVolume` 순서대로 이어 붙인 그래프 버스 번호입니다(그래프에 없으면 비어 있다). */
        vector<uint32>           _listBusVolumeStart; /**< 설명자 번호마다 `_listBusVolumeIndex` 안의 시작 칸입니다. */
        bool                     _bSlotsResolved{ false };
        bool                     _bDirty{ true }; /**< 스냅샷 · 세기 · 그래프가 바뀌어 `update` 가 버스 오프셋 · 센드 · 이펙트 값을 다시 구해야 하면 true 입니다. 바뀐 것이 없는 블록은 건너뛴다(쓰는 곳은 이 클래스뿐이라 값이 그대로 남는다). */
    };
} // namespace sw
