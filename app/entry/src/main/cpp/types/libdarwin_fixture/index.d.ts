export interface FixtureResult {
  stage: string;
  value: number;
  secondValue: number;
  reloadedValue: number;
  errno: number;
}

export const runBuiltInFixture: () => FixtureResult;
export const runBuiltInCounter: () => FixtureResult;
export const runBuiltInLinked: () => FixtureResult;
