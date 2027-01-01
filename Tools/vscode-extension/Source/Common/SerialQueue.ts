/** 비동기 일을 건 차례대로 하나씩 돌린다. 앞 일이 져도 다음 일은 돈다. vscode 를 모른다. */
export class SerialQueue {
    private tail: Promise<unknown> = Promise.resolve();

    /** @p work 의 결과를 돌려준다. @p work 안에서 같은 큐의 `run` 을 기다리면 서로 기다려 멈춘다. */
    run<T>(work: () => Promise<T>): Promise<T> {
        const result = this.tail.then(() => work());
        this.tail = result.catch(() => {});
        return result;
    }
}
