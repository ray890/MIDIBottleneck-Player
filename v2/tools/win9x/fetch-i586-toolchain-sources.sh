set -u
B=/root/build/P15-W98TC
mkdir -p "$B/src" "$B/gpg" && cd "$B/src"
export GNUPGHOME=$B/gpg; chmod 700 "$GNUPGHOME"
G=https://ftp.gnu.org/gnu
curl -fsSL -O $G/gcc/gcc-10.5.0/gcc-10.5.0.tar.xz
curl -fsSL -O $G/gcc/gcc-10.5.0/gcc-10.5.0.tar.xz.sig
curl -fsSL -O $G/gcc/gcc-10.5.0/sha512.sum
curl -fsSL -O $G/binutils/binutils-2.41.tar.xz
curl -fsSL -O $G/binutils/binutils-2.41.tar.xz.sig
curl -fsSL -O $G/gnu-keyring.gpg
M=https://sourceforge.net/projects/mingw-w64/files/mingw-w64/mingw-w64-release
curl -fsSL -o mingw-w64-v11.0.1.tar.bz2 $M/mingw-w64-v11.0.1.tar.bz2/download
curl -fsSL -o mingw-w64-v11.0.1.tar.bz2.sig $M/mingw-w64-v11.0.1.tar.bz2.sig/download
ls -l
echo "--- sha512 gcc"
grep "gcc-10.5.0.tar.xz" sha512.sum; sha512sum gcc-10.5.0.tar.xz
echo "--- sha256 (ours, for the record)"
sha256sum gcc-10.5.0.tar.xz binutils-2.41.tar.xz mingw-w64-v11.0.1.tar.bz2 | tee SHA256-OF-DOWNLOADS.txt
echo "--- gpg gnu keyring"
gpg --no-default-keyring --keyring ./gnu-keyring.gpg --verify gcc-10.5.0.tar.xz.sig gcc-10.5.0.tar.xz 2>&1 | tail -6
gpg --no-default-keyring --keyring ./gnu-keyring.gpg --verify binutils-2.41.tar.xz.sig binutils-2.41.tar.xz 2>&1 | tail -6
echo "--- gpg mingw-w64"
gpg --keyserver hkps://keyserver.ubuntu.com --recv-keys CAF5641F74F7DFBA88AE205693BDB53CD4EBC740 2>&1 | tail -3
gpg --verify mingw-w64-v11.0.1.tar.bz2.sig mingw-w64-v11.0.1.tar.bz2 2>&1 | tail -6
