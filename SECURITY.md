# Security

Please report a security problem in private: open [a private report on GitHub](https://github.com/Mouhand-Kaddo/bloodetcher/security/advisories/new). Please do not open a public issue for it.

Say which version you use, on which system, and how to make the problem happen. A small image or file that shows it helps a lot.

Fixes go into the newest release. Older versions are not updated.

BloodEtcher erases drives and asks for administrator rights to do it, so these matter most:

- writing to a drive that was not chosen, or that should have been refused
- an image, an archive, a drive or a file name that makes the app run something or write outside the drive
- a way for another program to use the part that runs with administrator rights
- a check that says a drive is right when it is not

BloodEtcher is written in Blood, which is a pre-release itself. Its checksums tell whether a file or drive has changed. They use code that nobody has audited.
