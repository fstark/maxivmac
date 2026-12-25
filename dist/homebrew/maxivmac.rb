# Recipe for `brew install fstark/tap/maxivmac`.  The published copy goes in
# Formula/maxivmac.rb of github.com/fstark/homebrew-tap.
class Maxivmac < Formula
  desc "68K Macintosh emulator, from the Mac 128K to the Mac II"
  homepage "https://github.com/fstark/maxivmac"
  license "GPL-2.0-only"
  # At the first release, add above the license:
  #   url "https://github.com/fstark/maxivmac/archive/refs/tags/v1.0.0.tar.gz"
  #   sha256 "..."
  head "https://github.com/fstark/maxivmac.git", branch: "master"

  depends_on "cmake" => :build
  depends_on "ninja" => :build
  depends_on "pkgconf" => :build
  depends_on arch: :arm64
  depends_on "gettext"
  depends_on "glib"
  depends_on "libslirp"
  depends_on :macos
  depends_on "sdl3"

  def install
    args = std_cmake_args
    # A release archive has no git history to read the version from
    args << "-DMAXIVMAC_VERSION=v#{version}" if build.stable?
    system "cmake", "-S", ".", "-B", "build", "-G", "Ninja", *args
    system "cmake", "--build", "build", "--target", "maxivmac"
    system "cmake", "--install", "build"
    bin.install_symlink prefix/"maxivmac.app/Contents/MacOS/maxivmac"
  end

  def caveats
    <<~EOS
      Run `maxivmac` from a terminal, or add the app to your Applications folder:
        ln -sf #{opt_prefix}/maxivmac.app /Applications/maxivmac.app
    EOS
  end

  test do
    assert_match version.to_s, shell_output("#{bin}/maxivmac --version") if build.stable?
    assert_match "--model=MODEL", shell_output("#{bin}/maxivmac --help 2>&1")
  end
end
