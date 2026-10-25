// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"regexp"
	"strings"
)

// Names are checked at registration only, so a list update never locks out an existing account.
// The text is leet-decoded, stripped of separators, and tested twice: as is and with repeated letters collapsed.
// ponytail: substring stems, so rare false positives (Scunthorpe) are possible; reject, user picks another name.
var badNameRe = regexp.MustCompile(`(?i)` + strings.Join([]string{
	// racist, homophobic, ableist slurs
	`nigg`, `niga`, `nigr`, `negro`, `negre`, `bougnoul`, `bicot`, `raton`, `chinetoque`, `youpin`, `feuj`, `sale(juif|arabe|noir|blanc)`,
	`kike`, `chink`, `gook`, `spic\b`, `wetback`, `paki\b`, `coon\b`, `beaner`, `towelhead`, `sandnig`,
	`fag`, `tapette`, `tarlouz`, `enculedepd`, `dyke`, `tranny`, `retard`, `mongol`, `autist`,
	// nazism, antisemitism, hate
	`hitler`, `nazi`, `heil`, `siegh`, `reich`, `1488|\b88\b`, `gasth`, `jewkill`, `killjew`, `killalljew`, `deathtojew`, `holocaust`,
	`auschwitz`, `zyklon`, `\bss\b`, `kkk`, `whitepower`, `whitepride`, `jihad`, `isis\b`, `alqaeda`, `bendladen`, `terroris`,
	`pedo`, `paedo`, `molest`, `rapist`, `\brape`, `viol(eur)?\b`, `childporn`, `lolicon`, `shota`,
	// insults, sexual, scatological
	`fuck`, `fuk`, `shit`, `cunt`, `bitch`, `whore`, `slut`, `bastard`, `asshole`, `dick`, `cock`, `penis`, `vagin`, `pussy`,
	`boob`, `tits`, `anus`, `cum\b`, `porn`, `hentai`, `sexe?\b`, `blowjob`, `handjob`, `rimjob`, `anal\b`, `orgasm`, `masturb`,
	`pute`, `salop`, `encul`, `connard`, `connasse`, `nique`, `ntm`, `fdp`, `batard`, `merde`, `couille`, `bite\b`, `chatte`,
	`suce`, `branl`, `pisse`, `caca`, `pipi`, `prout`, `poop`, `fart`, `pee\b`, `kys`, `suicid`,
}, "|"))

var leet = strings.NewReplacer("0", "o", "1", "i", "3", "e", "4", "a", "5", "s", "7", "t", "8", "b", "9", "g", "@", "a", "$", "s", "!", "i", "_", "", "-", "", "|", "i", "+", "t")

func collapse(s string) string {
	var b strings.Builder
	var last rune
	for _, r := range s {
		if r != last {
			b.WriteRune(r)
		}
		last = r
	}
	return b.String()
}

func badName(n string) bool {
	d := leet.Replace(strings.ToLower(n))
	return badNameRe.MatchString(d) || badNameRe.MatchString(collapse(d)) || badNameRe.MatchString(strings.ToLower(n))
}
