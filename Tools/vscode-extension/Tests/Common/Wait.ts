/** 조건이 참인 값을 줄 때까지 기다려 그 값을 준다. 시한을 넘기면 what 을 적어 진다. */
export async function waitUntil<T>(condition: () => T | Promise<T>, what: string, timeoutMs = 30000): Promise<NonNullable<T>> {
    const startTime = Date.now();
    for (;;) {
        const value = await condition();
        if (value) return value;
        if (Date.now() - startTime > timeoutMs) throw new Error(`${timeoutMs} ms 안에 되지 않았습니다: ${what}`);
        await new Promise(resolve => setTimeout(resolve, 50));
    }
}
