/**
 * @file DeferredStateRestore.h
 * @brief 열기 전에 받은 복원 바이트를 들고 있다가 열 때 적용하는 칸(`DeferredStateRestore`), 열기 결과(`GameStateInitResult`), 코덱 계약 선언(`SW_DEFERRED_STATE_RESTORE`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;

    /** @brief `DeferredStateRestore::open` 을 부르는 `initialize`(월드 상태 · 플레이어 상태 컴포넌트)의 결과입니다. */
    ENUM()
    enum class GameStateInitResult : uint8
    {
        Fresh = 0,          ///< 새 판이다. 여는 디렉터가 시작값(시작 돈, 첫 플래그)을 넣는다
        Restored,           ///< 보관하고 있던 세이브나 핫 리로드 바이트로 복원했다. 시작값은 넣지 않는다
        AlreadyInitialized, ///< 앞 디렉터가 이미 열었다. 설정은 무시하며, 새 판인지는 `isFreshGame` 으로 확인한다
        Refused,            ///< 설정이 선언된 범위 밖이라 열지 않았다(오류를 남겼다). 여는 디렉터는 시작을 멈춘다
    };

    /**
     * @class DeferredStateRestore
     * @brief 열기(카탈로그 · 설정 · 플레이 시작) 전에 받은 복원 바이트를 들고 있다가 열 때 적용하는 칸입니다. 받은 자리에서 읽지 못하는 컴포넌트는 모두 이것을 멤버로 듭니다.
     * @details 세이브 복원(`ComponentStateCodec::restoreObject`)은 `onBeginPlay` 나 디렉터의 `startGame` 보다 먼저 올 수 있고, 읽기에는 카탈로그가 있어야 한다(일지는 카탈로그에 없는
     *          퀘스트를 버린다). 열린 뒤에 받은 바이트는 바로 적용한다. 들고 있는 동안은 그 바이트가 곧 상태라 코덱이 그대로 뜬다.
     *          적용은 컴포넌트의 `readState` 이고, 성공 · 거절 모두 그 뒤에 `Component::onStateApplied` 가 불린다. 읽은 뒤 다시 세울 것은 거기에 둔다.
     *          컴포넌트는 `SW_DEFERRED_STATE_RESTORE( 멤버 )` 로 코덱에 알린다.
     *          언리얼은 `PostLoad` 가 BeginPlay 전에 끝나 보관이 없다. 여기는 카탈로그가 `onBeginPlay` 뒤에 서서 유니티 `OnAfterDeserialize` 를 열 때까지 늦춘다.
     */
    REFLECT( DevReflect )
    class DeferredStateRestore
    {
    public:
        REFLECT_BODY( DevReflect );
        DeferredStateRestore()
            : _heldBytes{}
            , _pHeldRemap{}
            , _bOpen{ SW_FALSE }
            , _bFreshGame{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        bool isOpen() const { return _bOpen == SW_TRUE; }
        bool isFreshGame() const { return _bFreshGame == SW_TRUE; }
        /** @brief 열기 전에 받아 들고 있는 바이트입니다. 비어 있지 않으면 이것이 곧 상태다(`ComponentStateCodec` 이 그대로 뜬다). */
        const vector<uint8>& getHeldBytes() const { return _heldBytes; }
        /** @brief 열기 전에 받은 바이트를 들고 있으면 true 입니다. 열기(`open`) 앞에서 물으면 이번 열기가 복원을 시도하는지 답한다. */
        bool hasHeldBytes() const { return _heldBytes.empty() == false; }

        /**
         * @brief 엽니다. 들고 있던 바이트가 있으면 @p component 의 `readState` 로 적용합니다. 부르는 쪽은 카탈로그 · 설정을 먼저 넣습니다.
         * @return 새 판, 복원, 이미 열림 중 하나입니다. 바이트를 읽지 못했으면 경고를 남기고 새 판(`Fresh`)입니다.
         */
        template <typename TComponent>
        [[nodiscard]] GameStateInitResult open( TComponent& component )
        {
            if ( _bOpen == SW_TRUE )
                return GameStateInitResult::AlreadyInitialized;
            _bOpen      = SW_TRUE;
            _bFreshGame = SW_TRUE;
            if ( _heldBytes.empty() || apply( component ) == false )
                return GameStateInitResult::Fresh;
            _bFreshGame = SW_FALSE;
            return GameStateInitResult::Restored;
        }
        /** @brief 닫습니다(플레이 끝, 다시 열지 못한 판). 다음 열기까지 받은 바이트는 다시 들고 있는다. */
        void close() { _bOpen = SW_FALSE; }
        /** @brief 들고 있던 바이트를 버리고 닫습니다. 풀로 돌아간 인스턴스가 앞 생의 바이트를 다음 생에 입히지 않게 한다. */
        void reset()
        {
            _heldBytes.clear();
            _pHeldRemap.reset();
            _bOpen      = SW_FALSE;
            _bFreshGame = SW_FALSE;
        }

        /** @brief 복원 바이트를 받습니다. 열리기 전이면 들고 있다가 `open` 에서, 열린 뒤면 바로 적용합니다. `ComponentStateCodec` 이 부릅니다. */
        template <typename TComponent>
        void receive( TComponent& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap = {} )
        {
            _heldBytes  = std::move( bytes );
            _pHeldRemap = pRemap;
            if ( _bOpen == SW_TRUE && apply( component ) )
                _bFreshGame = SW_FALSE;
        }

        /**
         * @brief 열린 상태를 다시 읽힌 카탈로그에 다시 묶습니다. 상태를 뜨고, @p reopen 으로 새 판에 열고, 같은 상태를 읽습니다(항목은 id 로 다시 찾는다). 게임 스레드 · 틱 밖에서 부릅니다.
         * @details 디렉터의 다시 묶기(`GameModeComponent::applyReloadedAssets`)와 같은 길이다. 디렉터가 다시 열어도 이 컴포넌트는 이미 열려 새 판을 받지 않으므로 스스로 따라간다.
         */
        template <typename TComponent, typename TReopen>
        void rebind( TComponent& component, const TReopen& reopen )
        {
            if ( _bOpen == SW_FALSE )
                return;
            Archive state;
            StateIO::writeObject( component, state );
            state.setReadModeAndResetPosition( true );
            reopen();
            reportRebind( component, component.readState( state ) );
        }
        /**
         * @brief 카탈로그 묶음 @p binding(`SharedAssetBinding`)이 다시 읽혀 새 판이 있으면 그 판에 묶고, 열린 상태를 @p reopen( 새 판 ) 으로 다시 엽니다(`rebind`).
         * @details 다시 묶기 앞뒤에 따로 할 일이 없는 컴포넌트의 몸통이다. 틱 뒤(`deferPostTickOnComponent`)에서 부른다.
         */
        template <typename TComponent, typename TBinding, typename TReopen>
        void relinkCatalog( TComponent& component, TBinding& binding, const TReopen& reopen )
        {
            binding.relink( [this, &component, &reopen]( const auto& catalog )
            {
                this->rebind( component, [&reopen, &catalog] // 제네릭 람다 안의 의존 호출은 `this->` 가 없으면 clang 이 this 를 쓰지 않는다고 본다
                { reopen( catalog ); } );
            } );
        }

        /**
         * @brief 열리기 전의 쓰기를 맡습니다. 쓰기이고 아직 열리지 않았으면 들고 있는 바이트를(없으면 아무것도) 쓰고 true 입니다 — 컴포넌트의 `serializeState` 는 자기 본문을 쓰지 않고 돌아간다.
         *        읽기이거나 열린 뒤면 false 입니다.
         * @details 들고 있는 바이트(복원한 직후의 두 번째 캡처)가 곧 상태라 빈 판을 쓰면 세이브를 잃는다. 들고 있는 것이 없는데 열리기 전이면 쓰지 않는다 —
         *          빈 판을 실으면 다음 열기가 새 판 대신 복원이 되어 시작값을 건너뛴다.
         */
        [[nodiscard]] bool writeBeforeOpen( StateIO& io ) const
        {
            if ( io.isReading() || _bOpen == SW_TRUE )
                return false;
            // shortcut: 열기 전에 다시 뜨면 옮기기 전의 id 가 그대로 실리고 id 기록에도 들지 않는다. 협동 자리가 세운 플레이어의 일지 · 가방은 다시 앉을 때까지 닫혀 있어 창에 끝이 없지만
            // 두 상태에는 오브젝트 id 가 없다. id 를 싣는 컴포넌트의 열기가 복원 루프의 BeginPlay 뒤로 밀리면 뜰 때 옮긴다.
            if ( _heldBytes.empty() == false )
                io.getArchive().writeBytes( _heldBytes.data(), _heldBytes.size() );
            return true;
        }

        /**
         * @brief 리플렉션 칸 뒤에 열 때 만드는 상태 @p slot 하나만 싣는 컴포넌트(가방 · 일지 · 평판 · 원소)의 `serializeState` 몸통입니다.
         * @param makeValue 읽을 때 빈 상태를 만드는 함수입니다(`StateIO::optionalValue`).
         */
        template <typename TComponent, typename TState, typename TMake>
        void serializeSlot( StateIO& io, TComponent& component, optional<TState>& slot, TMake&& makeValue ) const
        {
            if ( writeBeforeOpen( io ) )
                return;
            io.reflected( component );
            if ( io.optionalValue( slot, std::forward<TMake>( makeValue ) ) )
                io.end();
        }

    private:
        /** @brief 들고 있던 바이트를 적용하고 비웁니다. 읽지 못했으면 false 입니다. */
        template <typename TComponent>
        [[nodiscard]] bool apply( TComponent& component )
        {
            const vector<uint8>                   bytes  = std::move( _heldBytes );
            const shared_ptr<const ObjectIDRemap> pRemap = std::move( _pHeldRemap );
            _heldBytes.clear();
            Archive archive( bytes.data(), bytes.size() );
            archive.setObjectIDRemap( pRemap.get() );
            const bool bRestored = component.readState( archive );
            ComponentStateCodec::finishRestore( component, bRestored ); // 바로 읽기와 같은 마침(경고 · onStateApplied)
            return bRestored;
        }
        /** @brief 다시 묶기 결과를 알립니다. */
        SW_API static void reportRebind( const Component& component, bool bRebound );

    private:
        vector<uint8>                   _heldBytes;  ///< 열리기 전에 받은 복원 바이트
        shared_ptr<const ObjectIDRemap> _pHeldRemap; ///< 그 바이트의 오브젝트 id 를 옮길 표(없으면 옮기지 않는다)
        uint8                           _bOpen      : 1;
        uint8                           _bFreshGame : 1;
        [[maybe_unused]] uint8          _reserved   : 6;
    };
} // namespace sw

/**
 * @def SW_DEFERRED_STATE_RESTORE
 * @brief 받은 상태를 멤버 @p member(`DeferredStateRestore`)로 늦게 적용한다고 코덱에 알립니다(클래스 안, public). 없으면 코덱은 받은 자리에서 `readState` 로 읽는다.
 * @details 코덱이 길을 고르는 근거는 이 선언 하나다. 손으로 쓴 `restoreState` · `getPendingStateBytes` 는 `ComponentStateCodec::make` 의 static_assert 가 거절한다.
 */
#define SW_DEFERRED_STATE_RESTORE( member )                           \
    ::sw::DeferredStateRestore& getDeferredStateRestore()             \
    {                                                                 \
        return member;                                                \
    }                                                                 \
    const ::sw::DeferredStateRestore& getDeferredStateRestore() const \
    {                                                                 \
        return member;                                                \
    }
