# J-Link package folder

You do not need to put anything here. The image build downloads the J-Link version pinned in the [Dockerfile](../../Dockerfile) from SEGGER and installs it only if its SHA-256 matches. That download accepts SEGGER's terms of use. If it fails, the image is still built, without the J-Link software.

To use a package that you downloaded yourself, accepting SEGGER's licence there, put `JLink_Linux_<version>_x86_64.deb` here and build again. Git ignores it. [doc/build.md](../../../doc/build.md#j-link) says the rest.
