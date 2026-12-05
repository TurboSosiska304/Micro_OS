# The names of the releases

A version number says what a release promises to a program; a name says what it
promises to a person. The rule of this project: **the number is the contract
and the name is the greeting** - `kernel_version()`, the ABI and every file of
the tree carry the number and never the name, and the name lives in the title
of the release, in `docs/releases/`, on the site and in the tag message.

A tag is `vX.Y.Z`; a tag with a suffix is a candidate (`v2.0.0-rc1`) and
carries no name. The name is given to `X.Y.0`, and to a patch only if the patch
is the release the name was waiting for (it is not, by default).

## The theme: pictures

**A picture is a whole made of parts, and the parts are not the point.** A
Kandinsky composition is a dozen shapes that a person reads as one thing; a
Levitan sky is a minute of the day that the water agrees with; a Repin crowd is
eleven faces and one question. That is what a system is: a kernel, a library, a
desktop and a disk arranged so that a person sees a machine and not the parts.

The pictures are the Russian school, from the seascapes to the avant-garde,
because a name should be something a person can go and look at - and because a
picture, unlike a lighthouse, is not a thing on the coast: it is something
somebody made, which is what a release is.

| Version | Name | The picture | Why this release |
|---|---|---|---|
| **2.0.0** | **Composition** | Kandinsky, *Composition VII*, 1913 | the major that makes one whole of the parts: a policy of the MMU, a real `fork`, accounts with a group and a `setuid` bit, a desktop that starts itself and a wire with an address nobody typed - a dozen shapes read as one machine |
| 2.1.0 | Rooks | Savrasov, *The Rooks Have Come*, 1871 | the thaw after a major: the defects it left, the debts of `docs/debts.md`, and the first release a stranger runs for a month |
| 2.2.0 | Eternal Peace | Levitan, *Above the Eternal Peace*, 1894 | durability: the page cache a program can share, the second half of the journal, `fsync` - a machine left alone for years |
| 2.3.0 | Pompeii | Bryullov, *The Last Day of Pompeii*, 1833 | the storms: fault injection, a night of fuzzing, the errors a disk and an allocator make, and a machine that keeps its files |
| 2.4.0 | Peaches | Serov, *Girl with Peaches*, 1887 | the light of the last minor: the polish of the desktop, the applications of a person, the guide that a stranger reads |
| **3.0.0** | **Ninth Wave** | Aivazovsky, *The Ninth Wave*, 1850 | the morning after the storm: survivors on a mast at dawn - the major of the stranger, where an upgrade keeps the data, a rollback exists, and the packages arrive |
| 2.5.0 | **Morning** | Shishkin, *Morning in a Pine Forest*, 1889 | the morning after: the installer has written and verified since 2.4, and 2.5 is the first boot of the machine on its own disk, without the stick and without the other system |
| 2.6.0 (planned) | Bogatyrs | Vasnetsov, *Bogatyrs*, 1898 | the last guard before the wave: three horsemen on the border of the steppe, as three things hold the machine - the disk that keeps its files under a cut, the entry the kernel writes into the firmware's own NVRAM, and the races that are closed instead of being outrun |
| 2.7.0 | Knight at the Crossroads | Vasnetsov, *A Knight at the Crossroads*, 1878 | a program is a file: the stone at the fork is a format, and the rider is a person who built something outside the kernel's tree and has to choose how it is named, owned and run |
| 2.8.0 (planned) | Evening Bells | Levitan, *Evening Bells*, 1892 | the sound that crosses the water: the machine answers over the wire - an address it renews, a page it serves, a shell over a port and a clock that knows the hour of the place |
| 2.9.0 (planned) | Moonlit Night | Kuindzhi, *Moonlit Night on the Dnieper*, 1880 | the machine at rest on the machines the tree runs: it goes to sleep, keeps the hour across the night and comes back where it was, with its committed files - a still night over a wide water, which is the work |
| 4.0.0 (reserved) | Black Square | Malevich, *Black Square*, 1915 | the release that ends the oldest promise instead of adding one: the board of the ESP32, which this system has carried since it existed and which a machine of 2.0 no longer needs. A reserved name, and the decision is the owner's, not the autopilot's |

The ladder is a plan and not a promise of dates: a name belongs to the release
that takes it, and a release that moves keeps its name until it is cut (3.0
keeps *Ninth Wave* even if the ladder of 2.x is shorter or longer).

## The themes we did not take

* **the lighthouses** (Eddystone, Bell Rock, Skerryvore, Fastnet, La Jument,
  Cordouan) - a small light for a small machine, and the first proposal; it was
  good, and a picture is better: a lighthouse is a thing that warns, and a
  release is a thing that is used and looked at;
* **the small islands** (Saba, Socotra, Ischia, Formentera, Pitcairn, Tristan da
  Cunha) - a small machine as an island, but an island is a place you reach;
* **the hand tools of a workshop** (chisel, plane, rasp, brace) - the honesty
  of a tool, but a tool is used and a release is lived with.

## The rules of a name

* a name is the **short name of a painting** - one word where the picture has
  one (`Rooks`, `Peaches`, `Pompeii`), the number of the picture where that is
  its name (`Composition VII` is `Composition`), and the painter is written
  beside it in the notes and on the site;
* it is real, checkable, in the public domain, and not a trademark of a
  company;
* it is written in English in the title of the release and translated in the
  notes of a language that has the picture as a word of its own;
* it never appears in the ABI, in `kernel_version()`, in a path of the image or
  in a tag: the tag is `vX.Y.Z` and a script that reads it must not learn the
  name;
* the notes of a release open with the name and the sentence of what the number
  promises; the site shows the name under the version;
* a candidate carries no name until it is the release.

## Details (2.9 and 3.0)

The two named releases of the current ladder, with the same detail as the
candidates below (author, year, public-domain source):

- **2.9.0 Moonlit Night** — Arkhip Kuindzhi, *Moonlit Night on the Dnieper*,
  1880. Oil on canvas, 105 × 146 cm, Russian Museum. Public domain.
  Source: <https://commons.wikimedia.org/wiki/File:Kuindzhi_Moonlit_night_on_the_Dnieper_1880_grm_x2.jpg>
- **3.0.0 Ninth Wave** — Ivan Aivazovsky, *The Ninth Wave*, 1850. Oil on
  canvas, 221 × 332 cm, Russian Museum. Public domain.
  Source: <https://commons.wikimedia.org/wiki/File:Hovhannes_Aivazovsky_-_The_Ninth_Wave_-_Google_Art_Project.jpg>

## Candidates for 3.1–3.6

Three candidates per release. The **primary** is the recommended name; the
others stay as alternates. Every painting is by a painter who died more than 70
years ago (public domain). The manifest with file sizes is in
`docs/release-art/README.md`.

### 3.1 — the update (strong libc, signed `pkg`, the debts)

Theme (from `docs/roadmap-to-3.5.md`): a system that can be trusted to change
itself.

1. **Nikolai Ge, *What Is Truth?*** (1890), oil on canvas, Tretyakov Gallery.
   Public domain. <https://commons.wikimedia.org/wiki/File:What_is_truth.jpg>
   — Why it fits: the release answers "what is true?" with a checked signature
   and a proof; trust is verified, not declared.
2. **Ilya Repin, *Barge Haulers on the Volga*** (1870–1873), oil on canvas,
   Russian Museum. Public domain.
   <https://commons.wikimedia.org/wiki/File:Ilya_Repin_-_Barge_Haulers_on_the_Volga_-_Google_Art_Project.jpg>
   — Why it fits: the debts of the plan are paid by steady work, each pull
   counted, until the load moves.
3. **Ivan Kramskoi, *Christ in the Desert*** (1872), oil on canvas, Tretyakov
   Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Christ_in_the_Wilderness_-_Ivan_Kramskoy_-_Google_Cultural_Institute.jpg>
   — Why it fits: proof before the work goes public; a system tested in
   solitude before it is trusted.

### 3.2 — the radio

Theme: the machine on a network a person can use (association, server, clock).

1. **Isaac Levitan, *Fresh Wind. The Volga*** (1895), oil on canvas, Tretyakov
   Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:FreshWindOfLevitan.jpg>
   — Why it fits: the wind carries what the wire cannot; the machine speaks
   over the air and the hour comes with it.
2. **Ivan Aivazovsky, *The Rainbow*** (1873), oil on canvas, Tretyakov
   Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:%D0%90%D0%B9%D0%B2%D0%B0%D0%B7%D0%BE%D0%B2%D1%81%D0%BA%D0%B8%D0%B9_%28%D0%93%D0%B0%D0%B9%D0%B2%D0%B0%D0%B7%D0%BE%D0%B2%D1%81%D0%BA%D0%B8%D0%B9%29_%D0%98%D0%B2%D0%B0%D0%BD_%28%D0%9E%D0%B3%D0%B0%D0%BD%D0%B5%D1%81%29_%D0%9A%D0%BE%D0%BD%D1%81%D1%82%D0%B0%D0%BD%D1%82%D0%B8%D0%BD%D0%BE%D0%B2%D0%B8%D1%87_%D0%A0%D0%B0%D0%B4%D1%83%D0%B3%D0%B0.jpg>
   — Why it fits: a bridge in the air, seen from far away; a network is a link
   nobody touches.
3. **Arkhip Kuindzhi, *After a Rain*** (1879), oil on canvas, Tretyakov
   Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Kuindzhi_After_a_rain_1879.jpg>
   — Why it fits: the air clears and the distance answers; a connection that
   finally comes alive.

### 3.3 — the device (GPU / video)

Theme: graphics that are not a promise (blitter, plane, 100000 ops, video).

1. **Arkhip Kuindzhi, *Birch Grove*** (1879), oil on canvas, Tretyakov Gallery.
   Public domain.
   <https://commons.wikimedia.org/wiki/File:Archip_Iwanowitsch_Kuindshi_005.jpg>
   — Why it fits: light built from separate spots into one scene, the way a
   frame is built from pixels into one picture.
2. **Mikhail Vrubel, *Demon Seated*** (1890), oil on canvas, Tretyakov Gallery.
   Public domain. <https://commons.wikimedia.org/wiki/File:Vrubel_Demon.jpg>
   — Why it fits: a figure assembled from crystalline colour; the compositor
   assembles a scene from parts.
3. **Arkhip Kuindzhi, *Dnieper in the Morning*** (1881), oil on canvas,
   Tretyakov Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Kuindzhi_Dnieper_in_the_morning_1881.jpg>
   — Why it fits: the image comes into view, calm and whole; the frame appears
   on the panel as it should.

### 3.4 — the programs

Theme: software other people wrote (`git`, packages, strong libc part two).

1. **Ilya Repin, *Reply of the Zaporozhian Cossacks*** (1880–1891), oil on
   canvas, Russian Museum. Public domain.
   <https://commons.wikimedia.org/wiki/File:Ilja_Jefimowitsch_Repin_-_Reply_of_the_Zaporozhian_Cossacks_-_Yorck.jpg>
   — Why it fits: many authors, one letter; a system that runs programs written
   by other people.
2. **Nikolay Bogdanov-Belsky, *Mental Arithmetic*** (1895), oil on canvas,
   Tretyakov Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:BogdanovBelsky_UstnySchet.jpg>
   — Why it fits: a hard calculation done by living minds; the machine earns the
   right to run other people's work.
3. **Viktor Vasnetsov, *The Flying Carpet*** (1880), oil on canvas, Nizhny
   Novgorod Art Museum. Public domain.
   <https://commons.wikimedia.org/wiki/File:Vasnetsov_samolet.jpg>
   — Why it fits: a vehicle that carries what was made elsewhere; a package
   delivers a program to the machine.

### 3.5 — the many cores

Theme: the second processor, SMP (many workers, one task).

1. **Vasily Surikov, *Suvorov Crossing the Alps*** (1899), oil on canvas,
   Russian Museum. Public domain.
   <https://commons.wikimedia.org/wiki/File:Vasily_Surikov_-_Suvorov_Crossing_the_Alps_in_1799_-_Google_Art_Project.jpg>
   — Why it fits: one task, many hands, nobody dropped; many cores carrying one
   system over the pass.
2. **Konstantin Savitsky, *Repair Work on the Railway*** (1874), oil on canvas,
   Tretyakov Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Konstantin_Apollonowitsch_Sawizkij_001.jpg>
   — Why it fits: parallel workers on one line, the track kept whole; work
   divided without breaking the whole.
3. **Alexey Venetsianov, *On the Harvest. Summer*** (mid-1820s), oil on canvas,
   Tretyakov Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Venetsianov_Reaping,_Summer.jpg>
   — Why it fits: many hands in one field, the work shared and the field one.

### 3.6 — the voice of the machine

Theme: sound, HDA, PCM, Bach BWV 846 (a counted order of notes).

1. **Fyodor Bronnikov, *Hymn of the Pythagoreans to the Rising Sun*** (1869),
   oil on canvas, Tretyakov Gallery. Public domain.
   <https://commons.wikimedia.org/wiki/File:Bronnikov_gimnpifagoreizev.jpg>
   — Why it fits: music as a counted order; the gate demands ten seconds that
   match the score, not a single tone.
2. **Ilya Repin, *Slavic Composers*** (1872), oil on canvas, Moscow
   Conservatory. Public domain.
   <https://commons.wikimedia.org/wiki/File:Repin_Slavic_Composers.jpg>
   — Why it fits: many voices gathered in one room; the machine finds its own
   voice.
3. **Viktor Vasnetsov, *Gamayun, the Prophetic Bird*** (1897), oil on canvas,
   Dagestan Museum of Fine Arts. Public domain.
   <https://commons.wikimedia.org/wiki/File:Gamaun.jpg>
   — Why it fits: a bird that sings what it knows; a machine that plays a score
   note for note.
