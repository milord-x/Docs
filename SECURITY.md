# Security policy

Docs opens files that come from anywhere, so a file that makes it run code, read other files or reach the network is taken seriously.

## Supported versions

Only the latest release gets security fixes. Please check that the problem is still there in it.

## Reporting a problem

**Do not open a public issue.** Report it privately on GitHub:
[Security → Report a vulnerability](https://github.com/milord-x/Docs/security/advisories/new).

Please include:

- the version of Docs and your system;
- what an attacker can do, and how;
- a small file or the steps that show it. A file must hold nothing private.

You will get an answer within 7 days. When the fix is released, the advisory is published and you are named in it, unless you ask not to be.

## What counts

- a document, archive or picture that makes Docs run code, crash in a way that can be controlled, or read or write files it should not;
- a way around the sandbox that new files are opened in on Linux;
- a key or a document sent anywhere the user did not choose;
- a problem on the website that harms its visitors.

A file that only makes Docs slow or refuse to open it is an ordinary bug: open an issue for it.
