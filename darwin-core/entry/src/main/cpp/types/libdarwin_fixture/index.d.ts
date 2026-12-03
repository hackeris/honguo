export interface FixtureResult {
  stage: string;
  value: number;
  errno: number;
}

export const runBuiltInFixture: () => FixtureResult;
