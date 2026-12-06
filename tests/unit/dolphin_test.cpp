// SPDX-License-Identifier: MPL-2.0

#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <prism.h>
#include <string_view>

TEST(Dolphin, UninitializedBackend) {
  const std::unique_ptr<PrismContext, decltype(&prism_shutdown)> ctx{
      prism_init(nullptr), prism_shutdown};
  ASSERT_NE(ctx, nullptr);
  ASSERT_TRUE(prism_registry_exists(ctx.get(), PRISM_BACKEND_DOLPHIN));
  const std::unique_ptr<PrismBackend, decltype(&prism_backend_free)> backend{
      prism_registry_create(ctx.get(), PRISM_BACKEND_DOLPHIN),
      prism_backend_free};
  ASSERT_NE(backend, nullptr);
  EXPECT_EQ(std::string_view{prism_backend_name(backend.get())}, "Dolphin");
  const auto features = prism_backend_get_features(backend.get());
  constexpr auto expected =
      PRISM_BACKEND_IS_SCREEN_READER | PRISM_BACKEND_SUPPORTS_SPEAK |
      PRISM_BACKEND_SUPPORTS_OUTPUT | PRISM_BACKEND_SUPPORTS_STOP;
  EXPECT_EQ(features & ~static_cast<std::uint64_t>(
                           PRISM_BACKEND_IS_SUPPORTED_AT_RUNTIME),
            static_cast<std::uint64_t>(expected));
  EXPECT_EQ(prism_backend_speak(backend.get(), "test", false),
            PRISM_ERROR_NOT_INITIALIZED);
  EXPECT_EQ(prism_backend_output(backend.get(), "test", true),
            PRISM_ERROR_NOT_INITIALIZED);
  EXPECT_EQ(prism_backend_stop(backend.get()), PRISM_ERROR_NOT_INITIALIZED);
  EXPECT_EQ(prism_backend_braille(backend.get(), "test"),
            PRISM_ERROR_NOT_IMPLEMENTED);
}
