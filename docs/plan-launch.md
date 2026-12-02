# Coming out into the light: the staged launch

The owner's bar for the *big* appearance is `docs/plan-first-light.md` (the
radio, a video from the network, a hundred thousand operations on the device,
the project's own page on the machine). This file is the road **to** that bar:
small, honest steps, each of which is justified by something that already
exists, so that no step is a promise.

The rule of every step: **show only what a person can run today**, and say in
the same breath what does not work.

## Stages

| # | Stage | What goes out | What must be true first |
|---|---|---|---|
| 0 | **The kit** (private) | a clean build on a fresh machine, a README with a picture, a 90-second video, the release notes, the anonymity rules | `make test` 6/6, `integrity` green, the image boots on the owner's laptop |
| 1 | **Soft launch** | the project page, the `v2.8.0` release with assets, one post in **r/osdev** and the OSDev forum asking for feedback (not attention) | the desk comes up, the shell works, the honest "what does not work" list is written |
| 2 | **The video** | 90 seconds: boot to desk, `Ctrl+Alt+F1`, `demo3d`, `photo`, `installer`, `poweroff`; then Habr (ru) and a Show HN in the same week | `?2` the desk does not lag, `?3` the photo in tens of ms, `?5` install boots |
| 3 | **The method** | "The gate that cannot fail": the two fake gates, the tautology of the parity, the 900-second silence; what a gate must be to count | the article quotes real commits and real numbers |
| 4 | **The narrow doors** | CfP to OSFC/FOSDEM; a letter to the small board vendors with the demo; an NLnet/NGI Zero application | "first light" reached, or at least three of its four items |
| 5 | **First light** | the full demonstration, the page served by the machine, the video played by the machine | all four items of `docs/plan-first-light.md` |

## What each stage gives

* **0** costs a weekend and removes the reasons a stranger closes the tab.
* **1** brings **feedback**, not an audience: r/osdev will tell us what is
  wrong in an hour, and a bug report from a stranger is worth ten stars.
* **2** brings the audience; the video is the whole first impression, so it
  must not show a lagging desk or a tail behind the pointer.
* **3** brings **credibility with engineers** and the first contributor
  conversations; it is also the piece an AI-lab researcher would cite.
* **4** is where money and hardware start, and it only works after 1-3.
* **5** is the story we want told: the machine that shows itself off.

## The voice

The persona is fixed in `autopilot/ANONYMITY.md`: *a simple developer under a
funny nickname*. Never "expert", never "engineer at X"; self-deprecation about
the process, never about the work; the numbers are the authority.

## What must never be said

1. "AI wrote the OS". The truth is "a person with agents, and here are the
   gates": the first is a claim that invites a demonstration nobody can give,
   the second is checkable.
2. "Better than Linux". It is not a competition, and we lose it in public.
3. "WiFi is coming", "shaders soon", "Mesa port next". A date is a promise; a
   gate is a fact.
4. "It works on my machine" without the line, the number and the image.

## The first three actions, in order

1. **The kit**: README with one command, the honest list, and a screenshot;
   the video recorded from the build of today.
2. **The soft launch**: r/osdev + OSDev forum, with a question at the end (not
   a request for stars).
3. **The article**: written from the tree, citing the commits of the two fake
   gates and the 900-second silence.
