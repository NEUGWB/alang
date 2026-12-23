var count = 0
return {
    .next: fun() {
        count = count + 1
        return count
    },
    .label: 'shared module'
}
