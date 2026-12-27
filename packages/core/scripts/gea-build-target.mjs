/**
 * Resolve the target passed to compiler plugins.
 *
 * The build-config platform is selected by the Gea CLI, not inferred from the
 * machine executing the build. Apple target scripts may additionally state
 * their concrete platform; if both sources exist they must agree.
 */
export function resolveGeaBuildTarget({ configuredPlatform, applePlatform } = {}) {
  const configured = typeof configuredPlatform === 'string' ? configuredPlatform.trim() : ''
  const apple = typeof applePlatform === 'string' ? applePlatform.trim() : ''

  if (configured && apple && configured !== apple) {
    throw new Error(
      `Apple build platform "${apple}" does not match configured target "${configured}"`,
    )
  }

  return apple || configured
}
