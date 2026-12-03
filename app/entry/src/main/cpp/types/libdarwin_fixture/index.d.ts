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

export interface CliResult {
  stage: string;
  errno: number;
  exitCode: number;
  stdout: string;
}

export const runBuiltInCli: (argument: string) => CliResult;
