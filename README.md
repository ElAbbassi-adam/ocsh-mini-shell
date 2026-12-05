<div align="center">

<img src="assets/banner.svg" alt="ocsh, un shell écrit en C, par Adam EL ABBASSI" width="100%">

<img src="assets/demarrage.svg" alt="Démarrage : installer les prérequis, make, ./ocsh" width="100%">

<details>
<summary><code>copier les commandes</code></summary>

```bash
sudo apt install build-essential libreadline-dev
make
./ocsh
```

</details>

<img src="assets/commandes.svg" alt="Correspondance entre commandes ocsh et bash" width="100%">

<img src="assets/pouvoirs.svg" alt="Fonctionnalités : flux, processus, expansion, confort" width="100%">

<img src="assets/pipeline.svg" alt="Fonctionnement d'un pipe" width="100%">

<img src="assets/architecture.svg" alt="Rôle de chaque fichier source" width="100%">

<img src="assets/questions.svg" alt="Pourquoi go ne fait pas de fork, comment les zombies sont évités" width="100%">

<img src="assets/scripts.svg" alt="Exemple de script avec for et if" width="100%">

<details>
<summary><code>copier le script</code></summary>

```bash
# compte.ocsh
for nom in alpha beta
do
    say bonjour $nom >> noms.txt
done
if test -f noms.txt
then
    show noms.txt -> wc -l
else
    say fichier absent
fi
```

</details>

<img src="assets/limites.svg" alt="Limites du shell" width="100%">

<a href="https://github.com/ElAbbassi-adam">
<img src="assets/auteur.svg" alt="Auteur : Adam EL ABBASSI" width="100%">
</a>

**[Adam EL ABBASSI sur GitHub](https://github.com/ElAbbassi-adam)**

</div>
